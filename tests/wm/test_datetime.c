// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * wm tests: Settings' Date & Time page (wm/settings/automatic.c), opened by its row in General,
 * and the pages for the date and for the time over it (wm/settings/datetime.c), their Pickers
 * tapped by a finger and turned by the crown. The test is every service itself: it publishes
 * time/clock, minute by minute, phone/link and settings/time, and handles what comes of a tap, or
 * not.
 *
 * What preferences/edit holds is what the Pickers of the page open show after every step: the
 * clock's time as a page opens and until a Picker changes a value, and from then on the edit's own,
 * with the day no later than the month's last, told once a change. Whatever closes a page, before
 * Settings leaves or after, drops the edit, and nothing of the page is left behind. Set sends a
 * changed edit to time/set_local, a date with the time of day it is and a time with the date it is:
 * the page closes once the clock has it, and at no other reply.
 *
 * Without a phone there are the rows for the two pages alone, with a phone the switch as well, and
 * nothing to set by hand while it is on. A page that is open as it goes on closes.
 */
#include "harness.h"
#include "settings_pages.h"

#include "datacenter/datacenter.h"
#include "datacenter/fields.h"
#include "datacenter/topics/phone.h"
#include "datacenter/topics/settings.h"
#include "datacenter/topics/system.h"
#include "datacenter/topics/time.h"
#include "gui/gui.h"
#include "runtime/abi.h"
#include "settings/settings.h"
#include "src/stdlib/builtin/lv_tlsf.h"
#include "wm/input.h"
#include "wm/layer.h"
#include "wm/page_manager.h"

#include <string.h>

/* How long Settings waits for a reply (wm/settings/datetime.c, automatic.c) */
#define REPLY_MS    2000
#define CLOSED	    "pm: close S:system/preferences/"
#define DATE_CLOSED CLOSED "date.xml"
#define TIME_CLOSED CLOSED "time.xml"

/* How many pages are open: General and the list over the root, and one of the two over that */
enum {
	LIST = 2,
	PAGE
};

/* The Pickers in their pages' order, each named after the field it shows, and its first and last
 * value, the day's in a month of 31 */
static const struct {
	const char *page, *name, *format;
	int32_t first, last;
} fields[] = {
	{ "date", "year", "%d", 2000, 2099 }, { "date", "month", "%02d", 1, 12 },
	{ "date", "day", "%02d", 1, 31 },     { "time", "hour", "%02d", 0, 23 },
	{ "time", "minute", "%02d", 0, 59 },
};

/* Whether the field has a Picker on the page: one of the date's, or one of the time's */
static bool has(lv_obj_t *page, size_t field)
{
	const char *mark = strcmp(fields[field].page, "date") ? "hour" : "day";

	return lv_obj_find_by_name(page, mark) != NULL;
}

static const char *event_of(lv_obj_t *page)
{
	return has(page, 0) ? "setDate" : "setTime";
}

/* What dc_foreach() says: how often the edit was published, how many events came of the page, and
 * the subscriptions to either and to the clock */
struct count {
	unsigned int published, events, subscribers;
};

static const struct dc_topic *edit_topic(void)
{
	return settings_desc.topics[0];
}

static void count_topic(const struct dc_topic_info *info, void *user)
{
	struct count *n = user;

	if (info->t == edit_topic())
		n->published = info->count;
	if (info->t == settings_desc.events)
		n->events = info->count;
	if (info->t == edit_topic() || info->t == settings_desc.events || info->t == &dc_time_clock)
		n->subscribers += info->subscribers;
}

static struct count count(void)
{
	struct count n = { 0 };

	dc_foreach(count_topic, &n);
	return n;
}

/* The time the clock said last, that many ms after it was that */
static void clock_since(int year, int month, int day, int hour, int minute, uint32_t ms)
{
	const struct dc_time_clock now = { .minute_uptime_ms = osal_time_ms() - ms,
					   .year = (uint16_t)year,
					   .month = (uint8_t)month,
					   .day = (uint8_t)day,
					   .hour = (uint8_t)hour,
					   .minute = (uint8_t)minute };

	CHECK_EQ(dc_publish(&dc_time_clock, &now, sizeof(now)), DC_OK);
	run_for(20);
}

/* The clock's next minute, or a time it has been set to */
static void clock_at(int year, int month, int day, int hour, int minute)
{
	clock_since(year, month, day, hour, minute, 0);
}

/* The edit is want, as dc_format() writes it, and with a page each Picker on it shows its field:
 * the option selected of as many as there are, and the value over the caption */
static void holds(lv_obj_t *page, const char *want, unsigned int line)
{
	int32_t edit[6] = { 0 };
	char text[128] = "", number[8];
	const struct dc_field *f;
	lv_obj_t *picker, *value;
	int64_t v, days = 0;

	CHECK_EQ(dc_read(edit_topic(), edit, sizeof(edit)), DC_OK);
	dc_format(edit_topic(), edit, text, sizeof(text));
	if (strcmp(text, want) != 0) {
		printf("  FAIL %s:%u: %s\n", __FILE__, line, text);
		test_failures++;
	}
	f = dc_field_find(edit_topic(), "max_day");
	CHECK(f != NULL && dc_field_get_int(f, edit, &days) == DC_OK);
	for (size_t i = 0; page != NULL && i < DC_ARRAY_SIZE(fields); i++) {
		int32_t last = strcmp(fields[i].name, "day") ? fields[i].last : (int32_t)days;

		if (!has(page, i))
			continue;
		picker = part(page, fields[i].name);
		value = picker != NULL ? part(picker, "value") : NULL;
		f = dc_field_find(edit_topic(), fields[i].name);
		if (value == NULL || f == NULL || dc_field_get_int(f, edit, &v) != DC_OK) {
			test_failures++;
			continue;
		}
		lv_snprintf(number, sizeof(number), fields[i].format, (int)v);
		if ((int64_t)lv_roller_get_selected(picker) + fields[i].first != v ||
		    lv_roller_get_option_count(picker) != (uint32_t)(last - fields[i].first + 1) ||
		    (!lv_obj_has_state(picker, LV_STATE_FOCUSED) &&
		     strcmp(lv_label_get_text(value), number) != 0)) {
			printf("  FAIL %s:%u: the %s shows another value\n", __FILE__, line,
			       fields[i].name);
			test_failures++;
		}
	}
}

/* The Picker the crown turns, alone */
static bool chosen(lv_obj_t *page, const char *name)
{
	bool only = true;

	for (size_t i = 0; i < DC_ARRAY_SIZE(fields); i++) {
		lv_obj_t *obj = has(page, i) ? part(page, fields[i].name) : NULL;

		if (!has(page, i))
			continue;
		if (obj == NULL ||
		    lv_obj_has_state(obj, LV_STATE_FOCUSED) != !strcmp(name, fields[i].name))
			only = false;
	}
	return only;
}

static void detents(int n)
{
	const struct wm_input ev = { .kind = WM_INPUT_CROWN_TURN, .steps = n, .phases = 4 * n };

	CHECK(wm_input(&ev));
}

/* A slow turn by so many options, which take six contacts of the crown each and a little, its
 * motion to the end */
static void turn(int n)
{
	const struct wm_input ev = { .kind = WM_INPUT_CROWN_TURN,
				     .steps = n,
				     .phases = 6 * n + n / 10 };

	CHECK(wm_input(&ev));
	run_for(1100);
}

/* The minute the page shows, in what the edit holds with it */
static const char *with_minute(lv_obj_t *page, int *minute)
{
	static char want[128];

	*minute = (int)lv_roller_get_selected(part(page, "minute"));
	lv_snprintf(want, sizeof(want), "year=2050 month=5 max_day=31 day=16 hour=11 minute=%d",
		    *minute);
	return want;
}

/* What a Picker publishes, without the Picker */
static void say(const char *callback, const char *value)
{
	struct rtm_event ev = { 0 };

	strncpy(ev.callback, callback, sizeof(ev.callback) - 1);
	strncpy(ev.user_data, value, sizeof(ev.user_data) - 1);
	CHECK_EQ(dc_publish(settings_desc.events, &ev, sizeof(ev)), DC_OK);
	run_for(20);
}

/* A new edit under a page that stays open, as its end makes one */
static void discard(void)
{
	settings_desc.system->page_closed("date");
	run_for(20);
}

/* A slide of a page to its end */
static void slid(size_t depth, unsigned int line)
{
	run_for(CONFIG_JANUS_TR_SLIDE_MS + SLIDE_MARGIN_MS);
	if (pm_depth() != depth) {
		printf("  FAIL %s:%u: %u pages open\n", __FILE__, line, (unsigned int)pm_depth());
		test_failures++;
	}
}

/* Longer than a turn of the gui gives the data center: what is still to be delivered waits for the
 * turns after it */
static void take_time(const struct dc_topic *topic, const void *data, void *user)
{
	(void)topic;
	(void)data;
	(void)user;
	osal_sleep_ms(2);
}

/* Each field chosen by a tap, which changes nothing, then turned both ways and round both ends,
 * the others as they were; each option on the way published, once where it is the only one */
static void every_field(lv_obj_t *page)
{
	static const struct {
		const char *up, *last, *first;
	} want[] = {
		{ "year=2051 month=5 max_day=31 day=16 hour=11 minute=30",
		  "year=2099 month=5 max_day=31 day=16 hour=11 minute=30",
		  "year=2000 month=5 max_day=31 day=16 hour=11 minute=30" },
		{ "year=2050 month=6 max_day=30 day=16 hour=11 minute=30",
		  "year=2050 month=12 max_day=31 day=16 hour=11 minute=30",
		  "year=2050 month=1 max_day=31 day=16 hour=11 minute=30" },
		{ "year=2050 month=5 max_day=31 day=17 hour=11 minute=30",
		  "year=2050 month=5 max_day=31 day=31 hour=11 minute=30",
		  "year=2050 month=5 max_day=31 day=1 hour=11 minute=30" },
		{ "year=2050 month=5 max_day=31 day=16 hour=12 minute=30",
		  "year=2050 month=5 max_day=31 day=16 hour=23 minute=30",
		  "year=2050 month=5 max_day=31 day=16 hour=0 minute=30" },
		{ "year=2050 month=5 max_day=31 day=16 hour=11 minute=31",
		  "year=2050 month=5 max_day=31 day=16 hour=11 minute=59",
		  "year=2050 month=5 max_day=31 day=16 hour=11 minute=0" },
	};
	static const int32_t now[] = { 2050, 5, 16, 11, 30 };
	const char *start = "year=2050 month=5 max_day=31 day=16 hour=11 minute=30";
	unsigned int published;
	int from, to;
	dc_sub_t busy;

	discard();
	clock_at(2050, 5, 16, 11, 30);
	for (size_t i = 0; i < DC_ARRAY_SIZE(fields); i++) {
		if (!has(page, i))
			continue;
		published = count().published;
		tap(page, fields[i].name);
		run_for(20);
		CHECK(chosen(page, fields[i].name));
		holds(page, start, __LINE__);
		CHECK_EQ(count().published, published);

		turn(1);
		holds(page, want[i].up, __LINE__);
		turn(-1);
		holds(page, start, __LINE__);
		CHECK_EQ(count().published, published + 2);
		turn(fields[i].last - now[i]);
		holds(page, want[i].last, __LINE__);
		turn(1);
		holds(page, want[i].first, __LINE__);
		turn(-1);
		holds(page, want[i].last, __LINE__);
		turn(now[i] - fields[i].last);
		holds(page, start, __LINE__);
		CHECK(count().published >= published + 6);
	}
	if (has(page, 0))
		return;
	/* A detent in every turn of the gui, each while the one before still moves: none is lost,
	 * though the value of each comes back from the edit meanwhile, */
	(void)with_minute(page, &from);
	for (int i = 0; i < 20; i++) {
		detents(1);
		run_for(5);
	}
	run_for(1100);
	holds(page, with_minute(page, &to), __LINE__);
	CHECK(to >= from + 13);
	from = to;
	/* ... and later than the detents after it, when a turn of the gui has time for little */
	busy = dc_subscribe(settings_desc.events, gui_dc_exec(), take_time, NULL);
	CHECK(busy != NULL);
	for (int i = 0; i < 5; i++) {
		detents(-1);
		run_for(5);
	}
	run_for(1100);
	dc_unsubscribe(busy);
	holds(page, with_minute(page, &to), __LINE__);
	CHECK(to <= from - 3);
}

/* The day goes no further than the month's last, once a change, and stays there; the turn of a
 * Picker is modulo the days there are */
static void clamps(lv_obj_t *page)
{
	unsigned int published;

	discard();
	clock_at(2026, 1, 31, 10, 29);
	holds(page, "year=2026 month=1 max_day=31 day=31 hour=10 minute=29", __LINE__);
	published = count().published;
	tap(page, "month");
	turn(1);
	holds(page, "year=2026 month=2 max_day=28 day=28 hour=10 minute=29", __LINE__);
	CHECK_EQ(count().published, published + 1);
	turn(1);
	holds(page, "year=2026 month=3 max_day=31 day=28 hour=10 minute=29", __LINE__);
	tap(page, "day");
	turn(3);
	holds(page, "year=2026 month=3 max_day=31 day=31 hour=10 minute=29", __LINE__);
	tap(page, "month");
	turn(1);
	holds(page, "year=2026 month=4 max_day=30 day=30 hour=10 minute=29", __LINE__);
	tap(page, "day");
	turn(1);
	holds(page, "year=2026 month=4 max_day=30 day=1 hour=10 minute=29", __LINE__);
	turn(-1);
	holds(page, "year=2026 month=4 max_day=30 day=30 hour=10 minute=29", __LINE__);

	/* February's 29th, with the year */
	clock_at(2028, 2, 29, 10, 29);
	discard();
	holds(page, "year=2028 month=2 max_day=29 day=29 hour=10 minute=29", __LINE__);
	published = count().published;
	tap(page, "year");
	turn(1);
	holds(page, "year=2029 month=2 max_day=28 day=28 hour=10 minute=29", __LINE__);
	CHECK_EQ(count().published, published + 1);
	turn(-1);
	holds(page, "year=2028 month=2 max_day=29 day=28 hour=10 minute=29", __LINE__);

	/* A day that comes after the month it was for has gone */
	say("setDay", "31");
	holds(page, "year=2028 month=2 max_day=29 day=29 hour=10 minute=29", __LINE__);
}

/* A finger down on a Picker, moved by dy and back to where it was, and let go */
static void jitter(lv_obj_t *page, const char *name, int32_t dy)
{
	lv_obj_t *obj = part(page, name);
	lv_area_t at;
	int32_t x, y;

	if (obj == NULL)
		return;
	lv_obj_get_coords(obj, &at);
	x = (at.x1 + at.x2) / 2;
	y = (at.y1 + at.y2) / 2;
	finger(0, x, y, true);
	finger(50, x, y + dy, true);
	finger(50, x, y, true);
	finger(100, x, y, true);
	finger(50, x, y, false);
	run_for(400);
}

/* The clock moves a clean edit, minute, date and all, and leaves one that was changed */
static void clean_and_dirty(lv_obj_t *page)
{
	unsigned int published, events;

	discard();
	clock_at(2026, 2, 10, 10, 29);
	holds(page, "year=2026 month=2 max_day=28 day=10 hour=10 minute=29", __LINE__);
	clock_at(2026, 2, 10, 10, 30);
	holds(page, "year=2026 month=2 max_day=28 day=10 hour=10 minute=30", __LINE__);
	/* To a day the month shown before does not have, and over midnight */
	clock_at(2026, 12, 31, 23, 59);
	holds(page, "year=2026 month=12 max_day=31 day=31 hour=23 minute=59", __LINE__);
	clock_at(2027, 1, 1, 0, 0);
	holds(page, "year=2027 month=1 max_day=31 day=1 hour=0 minute=0", __LINE__);

	/* Values it has, from a finger that comes back to where it was among them, no numbers and
	 * numbers a field cannot have: clean as it was */
	published = count().published;
	tap(page, "minute");
	events = count().events;
	jitter(page, "minute", 6);
	CHECK_EQ(count().events, events);
	say("setYear", "2027");
	say("setMonth", "1");
	say("setDay", "1");
	say("setHour", "0");
	say("setMinute", "0");
	say("setMinute", "60");
	say("setHour", "-1");
	say("setDay", "0");
	say("setDay", "32");
	say("setMonth", "13");
	say("setYear", "1999");
	say("setYear", "2100");
	say("setYear", "");
	say("setYear", "2030x");
	say("other", "1");
	CHECK_EQ(count().published, published);
	clock_at(2027, 1, 1, 0, 1);
	holds(page, "year=2027 month=1 max_day=31 day=1 hour=0 minute=1", __LINE__);

	/* Changed, and changed back: the edit's own from the first change on */
	turn(1);
	holds(page, "year=2027 month=1 max_day=31 day=1 hour=0 minute=2", __LINE__);
	clock_at(2027, 1, 1, 0, 2);
	turn(1);
	holds(page, "year=2027 month=1 max_day=31 day=1 hour=0 minute=3", __LINE__);
	turn(-1);
	clock_at(2027, 1, 31, 23, 59);
	clock_at(2027, 2, 1, 0, 0);
	holds(page, "year=2027 month=1 max_day=31 day=1 hour=0 minute=2", __LINE__);

	/* A clock before the first year there is, and after the last */
	discard();
	clock_at(1970, 2, 28, 1, 2);
	holds(page, "year=2000 month=2 max_day=29 day=28 hour=1 minute=2", __LINE__);
	clock_at(2100, 1, 31, 1, 2);
	holds(page, "year=2099 month=1 max_day=31 day=31 hour=1 minute=2", __LINE__);
}

/* The page in both languages, its words changed in place; in no larger a place than they have */
static void words(lv_obj_t *page)
{
	/* In the order of fields */
	static const struct {
		const char *en, *zh;
	} captions[] = {
		{ "Year", "年" }, { "Month", "月" }, { "Day", "日" },
		{ "Hour", "时" }, { "Min", "分" },
	};
	bool date = has(page, 0);
	lv_obj_t *picker;

	for (int round = 0; round < 3; round++) {
		bool zh = round == 1;

		publish_language(zh ? "zh" : "en");
		run_for(50);
		if (date)
			shows(page, "title", zh ? "日期" : "Date", __LINE__);
		else
			shows(page, "title", zh ? "时间" : "Time", __LINE__);
		shows(page, "hint", zh ? "点选一格，转动表冠" : "Tap a field, turn the crown",
		      __LINE__);
		for (size_t i = 0; i < DC_ARRAY_SIZE(captions); i++) {
			picker = has(page, i) ? part(page, fields[i].name) : NULL;
			if (picker != NULL)
				shows(picker, "caption", zh ? captions[i].zh : captions[i].en,
				      __LINE__);
		}
	}
	CHECK(lv_obj_get_scroll_bottom(page) <= 0 && lv_obj_get_scroll_right(page) <= 0);
}

/* The list, opened from the root alone */
static lv_obj_t *over_general(lv_obj_t *root)
{
	return open_page(open_page(root, "general"), "datetime");
}

/* The page over the list closed by its title */
static void back_to(lv_obj_t *list, lv_obj_t *page, const char *closed)
{
	if (page == NULL)
		return;
	CHECK(lv_obj_get_height(part(page, "back")) >= 44);
	test_log_watch(closed);
	tap(page, "back");
	CHECK_EQ(test_log_hits, 1);
	test_log_watch(NULL);
	slid(LIST, __LINE__);
	CHECK(pm_settle() == list);
}

/* The page for the time open again on the clock's, whatever the last edit was, and made dirty */
static lv_obj_t *dirty_page(lv_obj_t *list, unsigned int line)
{
	lv_obj_t *page;

	clock_at(2026, 1, 31, 10, 29);
	page = open_page(list, "time");
	if (page == NULL)
		return NULL;
	holds(page, "year=2026 month=1 max_day=31 day=31 hour=10 minute=29", line);
	CHECK(chosen(page, "hour"));
	turn(2);
	clock_at(2026, 1, 31, 10, 30);
	holds(page, "year=2026 month=1 max_day=31 day=31 hour=12 minute=29", line);
	return page;
}

/* The edit is clean once its page has gone: the clock's time, which it follows; a turn's event
 * that comes only now changes nothing */
static void dropped(unsigned int line)
{
	holds(NULL, "year=2026 month=1 max_day=31 day=31 hour=10 minute=30", line);
	clock_at(2026, 2, 1, 0, 0);
	holds(NULL, "year=2026 month=2 max_day=28 day=1 hour=0 minute=0", line);
}

/* Every way out of a page, a dirty edit on it; idle subscriptions are there without Settings in
 * front */
static void ways_out(lv_obj_t *root, lv_obj_t *list, unsigned int idle)
{
	const struct apps_system *controller = settings_desc.system;
	lv_obj_t *page = dirty_page(list, __LINE__);

	if (page == NULL)
		return;
	CHECK_EQ(lv_obj_get_height(part(page, "cancel")), 64);
	CHECK_EQ(lv_obj_get_height(part(page, "set")), 64);
	test_log_watch(TIME_CLOSED);
	tap(page, "cancel");
	CHECK_EQ(test_log_hits, 1);
	test_log_watch(NULL);
	/* The page slides away with the values it had */
	run_for(CONFIG_JANUS_TR_SLIDE_MS / 2);
	CHECK_EQ(pm_depth(), PAGE);
	holds(page, "year=2026 month=1 max_day=31 day=31 hour=12 minute=29", __LINE__);
	slid(LIST, __LINE__);
	dropped(__LINE__);
	page = dirty_page(list, __LINE__);
	back_to(list, page, TIME_CLOSED);
	dropped(__LINE__);

	/* A swipe let go too early springs back, and the edit stays; the next goes all the way */
	page = dirty_page(list, __LINE__);
	swipe(5, 250, PANEL_W / 5, 0, 8, 50, false);
	slid(PAGE, __LINE__);
	holds(page, "year=2026 month=1 max_day=31 day=31 hour=12 minute=29", __LINE__);
	swipe(5, 250, PANEL_W / 2, 0, 8, 50, false);
	slid(LIST, __LINE__);
	dropped(__LINE__);

	CHECK(dirty_page(list, __LINE__) != NULL);
	CHECK_EQ(pm_back(), 0);
	slid(LIST, __LINE__);
	dropped(__LINE__);

	/* The other page opens on the clock's time as well, not on what this one was changed to */
	page = dirty_page(list, __LINE__);
	back_to(list, page, TIME_CLOSED);
	page = open_page(list, "date");
	CHECK(page != NULL && chosen(page, "day"));
	holds(page, "year=2026 month=1 max_day=31 day=31 hour=10 minute=30", __LINE__);
	back_to(list, page, DATE_CLOSED);

	/* Settings leaves the front with the page open, told first of the one, then of the other */
	CHECK(dirty_page(list, __LINE__) != NULL);
	controller->leave();
	pm_unwind();
	CHECK_EQ(count().subscribers, idle);
	clock_at(2026, 2, 1, 0, 0);
	CHECK_EQ(controller->enter(), 0);
	holds(NULL, "year=2026 month=2 max_day=28 day=1 hour=0 minute=0", __LINE__);
	/* ... and with the page closed as it does */
	page = dirty_page(over_general(root), __LINE__);
	if (page == NULL)
		return;
	tap(page, "cancel");
	pm_unwind();
	controller->leave();
	CHECK_EQ(count().subscribers, idle);
	CHECK_EQ(controller->enter(), 0);
	dropped(__LINE__);
}

/* The time service's side of Set: the times that came, and the last call, not replied to yet */
static struct {
	unsigned int count;
	dc_call_t call;
	struct dc_time_set_local to;
} s_set;

static void on_time_set(dc_call_t call, const void *args, void *user)
{
	(void)user;
	s_set.count++;
	s_set.call = call;
	memcpy(&s_set.to, args, sizeof(s_set.to));
}

/* Whether the clock was to be set since before to this time, or not at all (NULL) */
static void asked(unsigned int before, const char *want, unsigned int line)
{
	const struct dc_time_set_local *to = &s_set.to;
	char text[40];

	lv_snprintf(text, sizeof(text), "%d-%02d-%02d %02d:%02d:%02d", to->year, to->month, to->day,
		    to->hour, to->minute, to->second);
	if (s_set.count - before != (want != NULL) || (want && strcmp(text, want) != 0)) {
		printf("  FAIL %s:%u: %u asked for, the last %s\n", __FILE__, line,
		       s_set.count - before, text);
		test_failures++;
	}
}

static void set(lv_obj_t *page, const char *want, unsigned int line)
{
	unsigned int before = s_set.count;

	tap(page, "set");
	run_for(10);
	asked(before, want, line);
}

/* The service's reply to the last call: with DC_OK, after it has set the clock and said so */
static void reply(int status)
{
	const struct dc_time_set_local *to = &s_set.to;
	const struct dc_time_clock now = { .year = to->year,
					   .month = to->month,
					   .day = to->day,
					   .hour = to->hour,
					   .minute = to->minute,
					   .minute_uptime_ms =
						   osal_time_ms() - to->second * 1000u };

	if (status == DC_OK)
		CHECK_EQ(dc_publish(&dc_time_clock, &now, sizeof(now)), DC_OK);
	CHECK_EQ(dc_reply(s_set.call, status, NULL), DC_OK);
	run_for(10);
}

#define NOT_SET "Couldn't set the time"
#define IS_SET	"Date & time set"
/* The edit of dirty_page(), and the clock once it is set to that */
#define DIRTY	  "year=2026 month=1 max_day=31 day=31 hour=12 minute=29"
#define DIRTY_SET "2026-01-31 12:29:00"

/* The page stays, a write failed or not made: its edit too, which the clock leaves alone */
static void kept(lv_obj_t *page, const char *want, unsigned int line)
{
	run_for(CONFIG_JANUS_TR_SLIDE_MS + SLIDE_MARGIN_MS);
	CHECK(pm_depth() == PAGE && pm_settle() == page);
	clock_at(2026, 1, 31, 10, 31);
	holds(page, want, line);
}

/* The page open with a dirty edit: replies to Set that do not close it, then one that does */
static void replies(lv_obj_t *page)
{
	/* Nobody sets clocks */
	test_log_watch("settings: the clock not set");
	tap(page, "set");
	noticed(NOT_SET, __LINE__);
	CHECK_EQ(test_log_hits, 1);
	kept(page, DIRTY, __LINE__);

	/* Refused, nothing closed or said before that; a second tap meanwhile asks for nothing */
	CHECK_EQ(dc_command_handle(&dc_time_set_local, gui_dc_exec(), on_time_set, NULL), DC_OK);
	set(page, DIRTY_SET, __LINE__);
	set(page, NULL, __LINE__);
	kept(page, DIRTY, __LINE__);
	CHECK(lv_obj_find_by_name(lv_layer_top(), "text") == NULL);
	reply(DC_EINVAL);
	noticed(NOT_SET, __LINE__);
	CHECK_EQ(test_log_hits, 2);
	kept(page, DIRTY, __LINE__);

	/* No reply in time. The clock is set after all, and the reply too late to say so: the edit
	 * is still the page's own */
	set(page, DIRTY_SET, __LINE__);
	run_for(REPLY_MS / 2);
	CHECK(lv_obj_find_by_name(lv_layer_top(), "text") == NULL);
	run_for(REPLY_MS / 2);
	noticed(NOT_SET, __LINE__);
	CHECK_EQ(test_log_hits, 3);
	reply(DC_OK);
	noticed(NULL, __LINE__);
	kept(page, DIRTY, __LINE__);

	/* A value changed while the call waits is kept if it fails, and sent the next time */
	set(page, DIRTY_SET, __LINE__);
	turn(1);
	reply(DC_EINVAL);
	noticed(NOT_SET, __LINE__);
	kept(page, "year=2026 month=1 max_day=31 day=31 hour=13 minute=29", __LINE__);
	/* ... and lost if it succeeds: the page closes on the clock's new time */
	set(page, "2026-01-31 13:29:00", __LINE__);
	turn(1);
	holds(page, "year=2026 month=1 max_day=31 day=31 hour=14 minute=29", __LINE__);
	test_log_watch(TIME_CLOSED);
	reply(DC_OK);
	CHECK_EQ(test_log_hits, 1);
	CHECK_EQ(pm_depth(), PAGE);
	holds(page, "year=2026 month=1 max_day=31 day=31 hour=13 minute=29", __LINE__);
	noticed(IS_SET, __LINE__);
	slid(LIST, __LINE__);
	clock_at(2026, 1, 31, 13, 30);
	holds(NULL, "year=2026 month=1 max_day=31 day=31 hour=13 minute=30", __LINE__);
	CHECK_EQ(test_log_hits, 1);
	test_log_watch(NULL);
}

/* Set on an edit nobody changed: the page closes with the values it has, and that is all */
static void set_clean(lv_obj_t *list)
{
	lv_obj_t *page;

	clock_at(2026, 1, 31, 10, 29);
	page = open_page(list, "time");
	if (page == NULL)
		return;
	test_log_watch(TIME_CLOSED);
	set(page, NULL, __LINE__);
	CHECK_EQ(test_log_hits, 1);
	run_for(CONFIG_JANUS_TR_SLIDE_MS / 2);
	CHECK_EQ(pm_depth(), PAGE);
	holds(page, "year=2026 month=1 max_day=31 day=31 hour=10 minute=29", __LINE__);
	slid(LIST, __LINE__);
	CHECK_EQ(test_log_hits, 1);
	test_log_watch(NULL);
	noticed(NULL, __LINE__);
}

/* The clock, and that many ms after the start of its last minute as the date or the time is set:
 * what the time service is asked for */
static void set_from(lv_obj_t *list, const char *row, const char *callback, const char *value,
		     const int now[5], uint32_t ms, const char *want, unsigned int line)
{
	unsigned int before = s_set.count;
	lv_obj_t *page;

	clock_at(now[0], now[1], now[2], now[3], now[4]);
	page = open_page(list, row);
	if (page == NULL)
		return;
	say(callback, value);
	clock_since(now[0], now[1], now[2], now[3], now[4], ms);
	say(event_of(page), "");
	asked(before, want, line);
	if (s_set.count == before) {
		pm_unwind();
		return;
	}
	reply(DC_OK);
	noticed(IS_SET, line);
	slid(LIST, line);
}

/* A new date keeps the time of day, to the second it is as Set is tapped, and a new time starts its
 * minute and keeps the date it is then; also when the clock's next minute is not published yet */
static void keeps(lv_obj_t *list)
{
	static const int day[] = { 2026, 1, 31, 10, 29 }, leap[] = { 2028, 2, 29, 23, 59 },
			 year[] = { 2026, 12, 31, 23, 59 }, summer[] = { 2027, 3, 27, 1, 30 };

	set_from(list, "date", "setDay", "4", day, 17300, "2026-01-04 10:29:17", __LINE__);
	set_from(list, "date", "setDay", "4", day, 0, "2026-01-04 10:29:00", __LINE__);
	set_from(list, "date", "setDay", "4", day, 59900, "2026-01-04 10:29:59", __LINE__);
	set_from(list, "date", "setDay", "4", day, 60300, "2026-01-04 10:30:00", __LINE__);
	set_from(list, "date", "setMonth", "2", day, 5000, "2026-02-28 10:29:05", __LINE__);
	set_from(list, "date", "setYear", "2029", leap, 9000, "2029-02-28 23:59:09", __LINE__);
	/* The day changes under the finger: the date is the user's, the time goes on */
	set_from(list, "date", "setDay", "4", year, 62000, "2026-12-04 00:00:02", __LINE__);
	/* A time that date does not have is the time service's to place, as ever */
	set_from(list, "date", "setDay", "28", summer, 40000, "2027-03-28 01:30:40", __LINE__);
	set_from(list, "time", "setHour", "7", day, 17300, "2026-01-31 07:29:00", __LINE__);
	set_from(list, "time", "setMinute", "3", year, 59900, "2026-12-31 23:03:00", __LINE__);
	set_from(list, "time", "setMinute", "3", year, 61000, "2027-01-01 23:03:00", __LINE__);
	set_from(list, "time", "setHour", "7", leap, 61000, "2028-03-01 07:59:00", __LINE__);
	/* A clock that has stopped being published, days ago */
	set_from(list, "date", "setYear", "2027", day, 49u * 3600000 + 1500, "2027-01-31 11:29:01",
		 __LINE__);
}

/* A dirty edit sent, the page then closed in some way before the reply: it comes with another
 * page open, which stays, and nothing is said */
static void late(lv_obj_t *root, unsigned int line)
{
	lv_obj_t *general, *about;

	pm_unwind();
	run_for(20);
	general = open_page(root, "general");
	about = open_page(general, "about");
	if (about == NULL)
		return;
	reply(DC_OK);
	run_for(CONFIG_JANUS_TR_SLIDE_MS + SLIDE_MARGIN_MS);
	if (pm_depth() != 2 || pm_settle() != about) {
		printf("  FAIL %s:%u: another page closed\n", __FILE__, line);
		test_failures++;
		return;
	}
	noticed(NULL, line);
	go_back(general, about, CLOSED "about.xml");
	go_back(root, general, CLOSED "general.xml");
}

/* The page for the time over a new list, its edit sent */
static lv_obj_t *waiting_page(lv_obj_t *root, unsigned int line)
{
	lv_obj_t *page = dirty_page(over_general(root), line);

	if (page != NULL)
		set(page, DIRTY_SET, line);
	return page;
}

static void set_and_left(lv_obj_t *root)
{
	const struct apps_system *controller = settings_desc.system;
	lv_obj_t *page = waiting_page(root, __LINE__);

	if (page == NULL)
		return;
	tap(page, "back");
	slid(LIST, __LINE__);
	late(root, __LINE__);

	CHECK(waiting_page(root, __LINE__) != NULL);
	swipe(5, 250, PANEL_W / 2, 0, 8, 50, false);
	slid(LIST, __LINE__);
	late(root, __LINE__);

	/* A crown press: Settings leaves the front and its pages go, in this order or the other */
	CHECK(waiting_page(root, __LINE__) != NULL);
	controller->leave();
	pm_unwind();
	CHECK_EQ(controller->enter(), 0);
	late(root, __LINE__);
	CHECK(waiting_page(root, __LINE__) != NULL);
	pm_unwind();
	controller->leave();
	CHECK_EQ(controller->enter(), 0);
	late(root, __LINE__);
	/* Settings alone leaves, its page still there for the reply */
	page = waiting_page(root, __LINE__);
	controller->leave();
	reply(DC_OK);
	noticed(NULL, __LINE__);
	CHECK(pm_depth() == PAGE && pm_settle() == page);
	pm_unwind();
	CHECK_EQ(controller->enter(), 0);
}

/* The reply while a finger drags the page to the right: the page is the finger's, on the new time,
 * and closes only if the finger takes it all the way */
static void set_and_dragged(lv_obj_t *root)
{
	lv_obj_t *page;

	for (int far = 0; far < 2; far++) {
		int32_t dx = far ? PANEL_W / 2 : PANEL_W / 5;

		page = waiting_page(root, __LINE__);
		if (page == NULL)
			return;
		swipe(5, 250, dx, 0, 8, 50, true);
		test_log_watch(TIME_CLOSED);
		reply(DC_OK);
		noticed(IS_SET, __LINE__);
		CHECK_EQ(pm_depth(), PAGE);
		holds(page, DIRTY, __LINE__);
		finger(50, 5 + dx, 250, false);
		slid(far ? LIST : PAGE, __LINE__);
		CHECK_EQ(test_log_hits, 0);
		test_log_watch(NULL);
		/* Clean: it follows the clock */
		clock_at(2026, 1, 31, 12, 30);
		holds(far ? NULL : page, "year=2026 month=1 max_day=31 day=31 hour=12 minute=30",
		      __LINE__);
		pm_unwind();
		run_for(20);
	}
}

/* Set, Settings in front on a screen that is on, as a notice needs it */
static void sets(lv_obj_t *root)
{
	static const struct dc_system_screen on = { .state = DC_SCREEN_ON };
	lv_obj_t *list, *page;

	CHECK_EQ(dc_publish(&dc_system_screen, &on, sizeof(on)), DC_OK);
	run_for(10);
	list = over_general(root);
	page = dirty_page(list, __LINE__);
	if (page != NULL)
		replies(page);
	set_clean(list);
	keeps(list);
	pm_unwind();
	set_and_left(root);
	set_and_dragged(root);
	/* The page already on its way out as the reply comes: the clock is set, and it is said */
	page = waiting_page(root, __LINE__);
	if (page == NULL)
		return;
	publish_language("zh");
	tap(page, "back");
	reply(DC_OK);
	noticed("已设定日期与时间", __LINE__);
	slid(LIST, __LINE__);
	publish_language("en");
	pm_unwind();
	run_for(20);
}

/* ---- who sets the clock */

/* The settings service's side of the switch: what came, and the last call, not replied to yet */
static struct {
	unsigned int count;
	dc_call_t call;
	uint32_t mask;
	int automatic;
} s_change;

static void on_time_change(dc_call_t call, const void *args, void *user)
{
	const struct dc_settings_time_set *set = args;

	(void)user;
	s_change.count++;
	s_change.call = call;
	s_change.mask = set->mask;
	s_change.automatic = set->v.automatic;
}

static void phone_is(uint8_t state)
{
	const struct dc_phone_link link = { .state = state };

	CHECK_EQ(dc_publish(&dc_phone_link, &link, sizeof(link)), DC_OK);
	run_for(20);
}

/* The setting changes, by the service or a phone */
static void automatic_is(bool on)
{
	const struct dc_settings_time time = { .zone = "Europe/London", .automatic = on };

	CHECK_EQ(dc_publish(&dc_settings_time, &time, sizeof(time)), DC_OK);
	run_for(20);
}

static void change_reply(int status)
{
	if (status == DC_OK)
		automatic_is(s_change.automatic != 0);
	CHECK_EQ(dc_reply(s_change.call, status, NULL), DC_OK);
	run_for(20);
}

enum {
	NO_PHONE,
	BY_HAND,
	AUTOMATIC
};

/* The list as it is with this mode: what is there, what is not, and where the switch is */
static void lists(lv_obj_t *list, int mode, unsigned int line)
{
	static const struct {
		const char *name;
		bool shown[3];
	} parts[] = {
		{ "automatic", { false, true, true } },
		{ "note", { false, false, true } },
		{ "date", { true, true, false } },
		{ "time", { true, true, false } },
	};
	lv_obj_t *obj;

	/* The knob has gone all the way */
	run_for(200);
	for (size_t i = 0; i < DC_ARRAY_SIZE(parts); i++) {
		obj = part(list, parts[i].name);
		if (obj == NULL || lv_obj_is_hidden(obj) != parts[i].shown[mode])
			continue;
		printf("  FAIL %s:%u: %s is %sthere\n", __FILE__, line, parts[i].name,
		       parts[i].shown[mode] ? "not " : "");
		test_failures++;
	}
	obj = part(list, "switch");
	if (mode != NO_PHONE && obj != NULL &&
	    lv_obj_has_state(obj, LV_STATE_CHECKED) != (mode == AUTOMATIC)) {
		printf("  FAIL %s:%u: the switch is %s\n", __FILE__, line,
		       mode == AUTOMATIC ? "off" : "on");
		test_failures++;
	}
}

/* The switch tapped, anywhere on its row, which it takes the place of at once: whether that asks
 * for on or off, and for nothing else */
static void flip(lv_obj_t *list, bool on, unsigned int line)
{
	unsigned int before = s_change.count;

	tap(list, "automatic");
	run_for(20);
	if (s_change.count != before + 1 || s_change.automatic != (int)on ||
	    s_change.mask != 1u << DC_TIME_AUTOMATIC) {
		printf("  FAIL %s:%u: %u changes, the last to %d, mask %x\n", __FILE__, line,
		       s_change.count - before, s_change.automatic, (unsigned int)s_change.mask);
		test_failures++;
	}
	lists(list, on ? AUTOMATIC : BY_HAND, line);
}

#define NOT_CHANGED "Couldn't change setting"

/* The three states of the list, by the phone there is and by the setting */
static void modes(lv_obj_t *list)
{
	/* Nobody has said anything, and what the setting says without a phone does not matter */
	lists(list, NO_PHONE, __LINE__);
	automatic_is(true);
	lists(list, NO_PHONE, __LINE__);
	phone_is(DC_PHONE_NONE);
	lists(list, NO_PHONE, __LINE__);
	phone_is(DC_PHONE_AWAY);
	lists(list, AUTOMATIC, __LINE__);
	phone_is(DC_PHONE_CONNECTED);
	lists(list, AUTOMATIC, __LINE__);
	automatic_is(false);
	lists(list, BY_HAND, __LINE__);
	phone_is(DC_PHONE_AWAY);
	lists(list, BY_HAND, __LINE__);
	phone_is(DC_PHONE_NONE);
	lists(list, NO_PHONE, __LINE__);
	phone_is(DC_PHONE_UNAVAILABLE);
	lists(list, NO_PHONE, __LINE__);
	automatic_is(true);
	phone_is(DC_PHONE_AWAY);
	lists(list, AUTOMATIC, __LINE__);
}

/* Taps on the switch, and what the settings service makes of them */
static void switches(lv_obj_t *list)
{
	unsigned int before;

	/* Nobody takes it: back to what is true, and it is said */
	test_log_watch("settings: who sets the clock is not changed");
	tap(list, "automatic");
	noticed(NOT_CHANGED, __LINE__);
	CHECK_EQ(test_log_hits, 1);
	lists(list, AUTOMATIC, __LINE__);

	CHECK_EQ(dc_command_handle(&dc_settings_time_set, gui_dc_exec(), on_time_change, NULL),
		 DC_OK);
	flip(list, false, __LINE__);
	change_reply(DC_OK);
	noticed(NULL, __LINE__);
	lists(list, BY_HAND, __LINE__);
	flip(list, true, __LINE__);
	change_reply(DC_OK);
	lists(list, AUTOMATIC, __LINE__);

	/* Refused, and not answered in time */
	flip(list, false, __LINE__);
	change_reply(DC_EINVAL);
	noticed(NOT_CHANGED, __LINE__);
	CHECK_EQ(test_log_hits, 2);
	lists(list, AUTOMATIC, __LINE__);
	flip(list, false, __LINE__);
	run_for(REPLY_MS);
	noticed(NOT_CHANGED, __LINE__);
	CHECK_EQ(test_log_hits, 3);
	lists(list, AUTOMATIC, __LINE__);
	/* It is changed after all: what is true counts */
	change_reply(DC_OK);
	noticed(NULL, __LINE__);
	lists(list, BY_HAND, __LINE__);

	/* Tapped twice before the first one is answered: the last counts, and its answer */
	flip(list, true, __LINE__);
	{
		dc_call_t first = s_change.call;

		flip(list, false, __LINE__);
		automatic_is(true);
		dc_reply(first, DC_EINVAL, NULL);
		run_for(20);
		lists(list, BY_HAND, __LINE__);
		change_reply(DC_OK);
		noticed(NULL, __LINE__);
		lists(list, BY_HAND, __LINE__);
	}
	/* A phone turns it back meanwhile: its change came last */
	flip(list, true, __LINE__);
	automatic_is(true);
	automatic_is(false);
	dc_reply(s_change.call, DC_OK, NULL);
	run_for(20);
	lists(list, BY_HAND, __LINE__);
	CHECK_EQ(test_log_hits, 3);
	test_log_watch(NULL);

	/* The phone is forgotten under the finger */
	before = s_change.count;
	say("automatic", "");
	phone_is(DC_PHONE_NONE);
	lists(list, NO_PHONE, __LINE__);
	CHECK_EQ(s_change.count, before + 1);
	change_reply(DC_OK);
	say("automatic", "");
	CHECK_EQ(s_change.count, before + 1);
	phone_is(DC_PHONE_AWAY);
	automatic_is(true);
	lists(list, AUTOMATIC, __LINE__);
}

/* A row that goes from under a finger takes no tap: nothing is opened once the finger lets go, nor
 * once the row is back */
static void row_gone(lv_obj_t *list)
{
	lv_obj_t *row = part(list, "date");
	lv_area_t at;

	automatic_is(false);
	lv_obj_update_layout(list);
	lv_obj_get_coords(row, &at);
	finger(0, (at.x1 + at.x2) / 2, (at.y1 + at.y2) / 2, true);
	CHECK(lv_obj_has_state(row, LV_STATE_PRESSED));
	automatic_is(true);
	CHECK(!lv_obj_has_state(row, LV_STATE_PRESSED));
	automatic_is(false);
	finger(20, (at.x1 + at.x2) / 2, (at.y1 + at.y2) / 2, false);
	run_for(400);
	CHECK(!pm_open_pending());
	CHECK_EQ(pm_depth(), LIST);
	if (pm_depth() != LIST) {
		pm_back();
		slid(LIST, __LINE__);
	}
}

/* It goes on while there is something to be set by hand: that page closes, whatever it is at, and
 * the clock is not set */
static void taken_over(lv_obj_t *list)
{
	const struct dc_settings_time on = { .zone = "Europe/London", .automatic = 1 };
	const struct rtm_event tapped = { .callback = "setTime" };
	unsigned int before = s_set.count;
	lv_obj_t *page;

	/* At rest, with an edit */
	automatic_is(false);
	page = dirty_page(list, __LINE__);
	if (page == NULL)
		return;
	test_log_watch(TIME_CLOSED);
	automatic_is(true);
	CHECK_EQ(test_log_hits, 1);
	slid(LIST, __LINE__);
	CHECK(pm_settle() == list);
	lists(list, AUTOMATIC, __LINE__);
	dropped(__LINE__);
	automatic_is(false);
	page = open_page(list, "date");
	test_log_watch(DATE_CLOSED);
	automatic_is(true);
	CHECK_EQ(test_log_hits, 1);
	test_log_watch(NULL);
	slid(LIST, __LINE__);

	/* Asked for and not there yet, sliding in, sliding out, and in the hand of a finger */
	automatic_is(false);
	tap(list, "date");
	CHECK(pm_open_pending());
	automatic_is(true);
	CHECK(!pm_open_pending());
	slid(LIST, __LINE__);
	automatic_is(false);
	tap(list, "date");
	for (int i = 0; i < 200 && pm_open_pending(); i++)
		run_for(5);
	run_for(CONFIG_JANUS_TR_SLIDE_MS / 3);
	automatic_is(true);
	slid(LIST, __LINE__);
	automatic_is(false);
	page = open_page(list, "time");
	tap(page, "cancel");
	run_for(CONFIG_JANUS_TR_SLIDE_MS / 3);
	automatic_is(true);
	slid(LIST, __LINE__);
	automatic_is(false);
	page = dirty_page(list, __LINE__);
	swipe(5, 250, PANEL_W / 5, 0, 8, 50, true);
	automatic_is(true);
	finger(50, 5 + PANEL_W / 5, 250, false);
	slid(LIST, __LINE__);
	CHECK(pm_settle() == list);
	dropped(__LINE__);

	/* Set crosses with it: the tap comes first, and the phone's change is there already */
	CHECK_EQ(s_set.count, before);
	automatic_is(false);
	page = dirty_page(list, __LINE__);
	CHECK_EQ(dc_publish(settings_desc.events, &tapped, sizeof(tapped)), DC_OK);
	CHECK_EQ(dc_publish(&dc_settings_time, &on, sizeof(on)), DC_OK);
	run_for(20);
	CHECK_EQ(s_set.count, before);
	slid(LIST, __LINE__);
	/* The clock is being set as it goes on: nobody hears how that went */
	automatic_is(false);
	page = dirty_page(list, __LINE__);
	set(page, DIRTY_SET, __LINE__);
	automatic_is(true);
	slid(LIST, __LINE__);
	reply(DC_OK);
	noticed(NULL, __LINE__);
	CHECK(pm_settle() == list);

	/* Another page is none of its business, nor is a watch without a phone, its switch on */
	automatic_is(false);
	phone_is(DC_PHONE_NONE);
	page = dirty_page(list, __LINE__);
	automatic_is(true);
	slid(PAGE, __LINE__);
	holds(page, DIRTY, __LINE__);
	/* A phone is paired with meanwhile */
	phone_is(DC_PHONE_CONNECTED);
	slid(LIST, __LINE__);
	lists(list, AUTOMATIC, __LINE__);
}

/* The rows' values and the page's words in both languages, in no larger a place than they have */
static void list_words(lv_obj_t *list)
{
	const struct dc_settings_locale zh = { .language = "zh", .hour12 = 1 };

	phone_is(DC_PHONE_AWAY);
	automatic_is(false);
	clock_at(2026, 12, 7, 22, 5);
	shows(list, "title", "Date & Time", __LINE__);
	shows(list, "date_value", "Dec 7, 2026", __LINE__);
	shows(list, "time_value", "22:05 ", __LINE__);
	CHECK_EQ(dc_publish(&dc_settings_locale, &zh, sizeof(zh)), DC_OK);
	run_for(50);
	shows(list, "title", "日期与时间", __LINE__);
	shows(list, "date_value", "2026年12月7日", __LINE__);
	shows(list, "time_value", "下午10:05", __LINE__);
	automatic_is(true);
	shows(list, "note", "日期与时间由手机设定。", __LINE__);
	publish_language("en");
	run_for(50);
	shows(list, "note", "Your phone sets the date and time.", __LINE__);
}

static void who(lv_obj_t *root)
{
	lv_obj_t *list = over_general(root);

	if (list == NULL)
		return;
	modes(list);
	switches(list);
	row_gone(list);
	taken_over(list);
	list_words(list);
	/* Settings leaves with a change on its way, which goes on, and comes to what is true */
	flip(list, false, __LINE__);
	settings_desc.system->leave();
	change_reply(DC_EINVAL);
	noticed(NULL, __LINE__);
	CHECK_EQ(settings_desc.system->enter(), 0);
	run_for(20);
	lists(list, AUTOMATIC, __LINE__);
	/* As it was before */
	phone_is(DC_PHONE_UNAVAILABLE);
	pm_unwind();
	run_for(20);
}

void test_datetime(void)
{
	lv_mem_monitor_t before = { 0 }, after = { 0 };
	size_t split = lv_tlsf_block_size_min() + lv_tlsf_alloc_overhead();
	struct pm_page *base;
	unsigned int others = count().subscribers, idle;
	lv_obj_t *root, *general, *list, *page;
	uint32_t boxes;

	publish_language("en");
	base = pm_page_build(&settings_desc, "root");
	CHECK(base != NULL);
	if (base == NULL)
		return;
	pm_page_show(base);
	run_for(50);
	root = pm_page_host(base);
	boxes = lv_obj_get_child_count(lv_obj_get_parent(root));
	idle = count().subscribers;

	/* No clock yet: the first minute there is */
	CHECK_EQ(settings_desc.system->enter(), 0);
	holds(NULL, "year=2000 month=1 max_day=31 day=1 hour=0 minute=0", __LINE__);
	clock_at(2026, 12, 17, 10, 29);
	list = over_general(root);
	page = open_page(list, "date");
	if (page != NULL) {
		CHECK(chosen(page, "day"));
		holds(page, "year=2026 month=12 max_day=31 day=17 hour=10 minute=29", __LINE__);
		words(page);
		every_field(page);
		clamps(page);
		back_to(list, page, DATE_CLOSED);
	}
	clock_at(2026, 12, 17, 10, 29);
	page = open_page(list, "time");
	if (page != NULL) {
		CHECK(chosen(page, "hour"));
		words(page);
		every_field(page);
		clean_and_dirty(page);
		back_to(list, page, TIME_CLOSED);
	}
	if (list == NULL)
		return;
	ways_out(root, list, idle);
	pm_unwind();
	sets(root);
	who(root);

	/* Opened, used and closed twice more, nothing of it is left: no page, no subscription, and
	 * LVGL's memory as it was before */
	for (int round = 0; round < 2; round++) {
		run_for(100);
		lv_mem_monitor(&before);
		general = open_page(root, "general");
		list = open_page(general, "datetime");
		page = dirty_page(list, __LINE__);
		if (page == NULL)
			break;
		back_to(list, page, TIME_CLOSED);
		go_back(general, list, CLOSED "datetime.xml");
		go_back(root, general, CLOSED "general.xml");
		run_for(100);
		lv_mem_monitor(&after);
	}
	CHECK_EQ(lv_obj_get_child_count(lv_obj_get_parent(root)), boxes);
	CHECK_EQ(after.used_cnt, before.used_cnt);
	/* But for a remainder too small to split off, which a block keeps or not */
	CHECK(before.free_size < after.free_size + split);
	settings_desc.system->leave();
	pm_unwind();
	pm_page_drop(base);
	run_for(20);
	CHECK_EQ(count().subscribers, others);
	CHECK(layer_top() == NULL || strcmp(layer_top()->name, "app") != 0);
}
