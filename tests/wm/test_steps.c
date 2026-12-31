// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * wm tests: Steps (wm/steps/), its controller called as the app manager calls it and its page
 * built by the page manager, with the test in the place of the health service, which answers
 * health/history a few buckets at a time. What the topics of the surface say of a history, what
 * the page makes of them in each state, language and clock, when the history is asked for and when
 * not, what a launch shows first, and how its three parts move under the crown and a finger.
 */
#include "harness.h"
#include "settings_pages.h"

#include "datacenter/datacenter.h"
#include "datacenter/topics/health.h"
#include "datacenter/topics/settings.h"
#include "datacenter/topics/time.h"
#include "gui/gui.h"
#include "steps/steps.h"
#include "wm/input.h"
#include "wm/navigation.h"
#include "wm/page_manager.h"

#include <string.h>

/* 2026-12-23, a Wednesday, 00:00 in China */
#define ZONE	 480
#define MIDNIGHT (20810u * 86400u - ZONE * 60u)
#define HOUR	 3600u
#define DAY	 86400u
/* A detent in px, from one part of the Scroll to the next, how far it goes, and the most a finger's
 * or the crown's way takes */
#define DETENT	  56
#define PART	  392
#define END	  784
#define SETTLE_MS 900

/* The service's side of health/history */
#define MOST 200
static struct {
	struct dc_health_bucket buckets[MOST];
	uint16_t count;
	int status;
	uint32_t id;
	/* How often it was asked, and at which time the history is another one from then on */
	unsigned int asks, lost_at;
	/* It says that there is more, and gives the key it was asked with to go on */
	bool stuck;
} s_history;

static int on_history(const void *key, void *buf, size_t size, size_t *len, void *user)
{
	struct dc_health_history head = { 0 };
	size_t room = (size - sizeof(head)) / sizeof(struct dc_health_bucket);
	uint8_t *out = (uint8_t *)buf + sizeof(head);
	uint32_t from;

	(void)user;
	memcpy(&from, key, sizeof(from));
	s_history.asks++;
	if (s_history.status != DC_OK)
		return s_history.status;
	if (s_history.asks == s_history.lost_at)
		s_history.id++;
	head.id = s_history.id;
	for (uint16_t i = 0; i < s_history.count; i++) {
		const struct dc_health_bucket *b = &s_history.buckets[i];

		if (b->start < from)
			continue;
		if (head.count == room) {
			head.more = 1;
			head.next = b->start;
			break;
		}
		memcpy(out + head.count++ * sizeof(*b), b, sizeof(*b));
	}
	if (s_history.stuck) {
		head.more = 1;
		head.next = from;
	}
	memcpy(buf, &head, sizeof(head));
	*len = sizeof(head) + head.count * sizeof(struct dc_health_bucket);
	return DC_OK;
}

static void walked(uint32_t start, uint32_t steps)
{
	if (s_history.count < MOST)
		s_history.buckets[s_history.count++] = (struct dc_health_bucket){
			.start = start, .steps = steps, .utc_offset_min = ZONE
		};
}

static void steps_are(uint32_t steps, uint32_t goal, uint32_t meters)
{
	const struct dc_health_steps s = { .steps = steps, .goal = goal, .meters = meters };

	CHECK_EQ(dc_publish(&dc_health_steps, &s, sizeof(s)), DC_OK);
	run_for(20);
}

static void time_is(uint32_t epoch, int16_t offset)
{
	const struct dc_time_clock t = { .epoch = epoch, .utc_offset_min = offset, .month = 12 };

	CHECK_EQ(dc_publish(&dc_time_clock, &t, sizeof(t)), DC_OK);
	run_for(20);
}

static void locale(const char *language, uint8_t hour12)
{
	struct dc_settings_locale l = { .hour12 = hour12 };

	strncpy(l.language, language, sizeof(l.language) - 1);
	CHECK_EQ(dc_publish(&dc_settings_locale, &l, sizeof(l)), DC_OK);
	run_for(50);
}

/* A topic of the surface has that value, as dc_format() writes it */
static void has(const char *name, const char *want, unsigned int line)
{
	uint8_t value[128];
	char text[400] = "";

	for (size_t i = 0; i < steps_desc.ntopics; i++) {
		const struct dc_topic *t = steps_desc.topics[i];

		if (strcmp(t->name, name) || t->size > sizeof(value) ||
		    dc_read(t, value, t->size) != DC_OK)
			continue;
		dc_format(t, value, text, sizeof(text));
	}
	if (strcmp(text, want)) {
		printf("  FAIL %s:%u: %s is\n  %s\n  and not\n  %s\n", __FILE__, line, name, text,
		       want);
		test_failures++;
	}
}

#define NO_HOURS "values=0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0 "

/* The subscriptions to what the controller follows, those of the page among them */
static void count_followers(const struct dc_topic_info *info, void *user)
{
	if (info->t == &dc_health_steps || info->t == &dc_time_clock)
		*(unsigned int *)user += info->subscribers;
}

static unsigned int followers(void)
{
	unsigned int n = 0;

	dc_foreach(count_followers, &n);
	return n;
}

/* What the controller makes of a history, without the page */
static void topics(void)
{
	const struct apps_system *controller = steps_desc.system;
	unsigned int before = followers(), asks;

	/* Nobody has set the clock: no history, and asked again with each minute until there is
	 * one, for the time it says itself, not a turn later */
	s_history.status = DC_ENODATA;
	time_is(600, 0);
	steps_are(0, 8000, 0);
	CHECK_EQ(controller->enter(), 0);
	CHECK_EQ(s_history.asks, 1);
	has("steps/today", "reached=0 wide=0 counted=1", __LINE__);
	has("steps/hours", NO_HOURS "full=0 half=0 from=0 to=0 state=0", __LINE__);
	has("steps/days",
	    "before=0,0,0,0,0,0,0 today=0,0,0,0,0,0,0 full=8000 goal=8000 mean=0 day0=0 day1=0 "
	    "day2=0 day3=0 day4=0 day5=0 day6=0 state=0",
	    __LINE__);
	time_is(660, 0);
	asks = s_history.asks;
	time_is(720, 0);
	CHECK_EQ(s_history.asks, asks + 1);

	/* Set now, and there are no steps in it */
	s_history.status = DC_OK;
	time_is(MIDNIGHT + 7 * HOUR, ZONE);
	has("steps/hours", NO_HOURS "full=1000 half=500 from=0 to=0 state=1", __LINE__);
	has("steps/days",
	    "before=0,0,0,0,0,0,0 today=0,0,0,0,0,0,0 full=8000 goal=8000 mean=0 day0=4 day1=5 "
	    "day2=6 day3=0 day4=1 day5=2 day6=3 state=1",
	    __LINE__);

	/* Within the quarter nothing is asked for, whatever the clock and the steps say; with the
	 * next one and with another zone everything is */
	asks = s_history.asks;
	time_is(MIDNIGHT + 7 * HOUR + 840, ZONE);
	steps_are(10, 8000, 0);
	steps_are(20, 8000, 0);
	CHECK_EQ(s_history.asks, asks);
	walked(MIDNIGHT - 5 * DAY + 9 * HOUR, 9000);
	walked(MIDNIGHT - DAY + 9 * HOUR, 70000);
	walked(MIDNIGHT + 7 * HOUR, 20);
	time_is(MIDNIGHT + 7 * HOUR + 900, ZONE);
	CHECK(s_history.asks > asks);
	has("steps/hours",
	    "values=0,0,0,0,0,0,0,20,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0 full=1000 half=500 from=7 "
	    "to=8 state=2",
	    __LINE__);
	/* More than a series holds is the most it does; the mean is of what there was */
	has("steps/days",
	    "before=0,9000,0,0,0,65535,0 today=0,0,0,0,0,0,20 full=65535 goal=8000 mean=13170 "
	    "day0=4 day1=5 day2=6 day3=0 day4=1 day5=2 day6=3 state=2",
	    __LINE__);
	asks = s_history.asks;
	time_is(MIDNIGHT + 7 * HOUR + 960, ZONE + 60);
	CHECK_EQ(s_history.asks, asks + 1);
	time_is(MIDNIGHT + 7 * HOUR + 1020, ZONE);

	/* Fewer steps: a clock set back has taken some away, or a day has begun */
	asks = s_history.asks;
	steps_are(5, 8000, 0);
	CHECK_EQ(s_history.asks, asks + 1);
	/* Another goal is in the days without asking */
	s_history.count = 1;
	steps_are(5, 12000, 0);
	CHECK_EQ(s_history.asks, asks + 1);
	has("steps/days",
	    "before=0,9000,0,0,0,65535,0 today=0,0,0,0,0,0,20 full=65535 goal=12000 mean=13170 "
	    "day0=4 day1=5 day2=6 day3=0 day4=1 day5=2 day6=3 state=2",
	    __LINE__);

	/* The goal is reached at itself, and never without one */
	steps_are(11999, 12000, 0);
	has("steps/today", "reached=0 wide=1 counted=1", __LINE__);
	steps_are(12000, 12000, 0);
	has("steps/today", "reached=1 wide=1 counted=1", __LINE__);
	steps_are(9999, 9999, 0);
	has("steps/today", "reached=1 wide=0 counted=1", __LINE__);
	steps_are(0, 0, 0);
	has("steps/today", "reached=0 wide=0 counted=0", __LINE__);

	/* Gone: nothing is followed or asked for any more */
	controller->leave();
	CHECK_EQ(followers(), before);
	asks = s_history.asks;
	time_is(MIDNIGHT + 9 * HOUR, ZONE);
	steps_are(1, 8000, 0);
	CHECK_EQ(s_history.asks, asks);
}

/* A history of more than one answer */
static void long_history(void)
{
	const struct apps_system *controller = steps_desc.system;
	unsigned int asks;

	/* The whole of yesterday but its last quarter, 95 quarters of an hour, and one today */
	s_history.count = 0;
	for (uint32_t i = 0; i < 95; i++)
		walked(MIDNIGHT - DAY + i * 900, 10 + i);
	walked(MIDNIGHT, 3);
	time_is(MIDNIGHT + HOUR, ZONE);
	asks = s_history.asks;
	CHECK_EQ(controller->enter(), 0);
	CHECK(s_history.asks > asks + 1);
	run_for(20);
#define WHOLE                                                                                      \
	"before=0,0,0,0,0,5415,0 today=0,0,0,0,0,0,3 full=8000 goal=8000 mean=2709 day0=4 day1=5 " \
	"day2=6 day3=0 day4=1 day5=2 day6=3 state=2"
	has("steps/days", WHOLE, __LINE__);

	/* Lost while it is read: what there is of two is not shown, and the next minute has it */
	s_history.lost_at = s_history.asks + 2;
	time_is(MIDNIGHT + HOUR + 900, ZONE);
	has("steps/days",
	    "before=0,0,0,0,0,0,0 today=0,0,0,0,0,0,0 full=8000 goal=8000 mean=0 day0=0 day1=0 "
	    "day2=0 day3=0 day4=0 day5=0 day6=0 state=0",
	    __LINE__);
	time_is(MIDNIGHT + HOUR + 960, ZONE);
	has("steps/days", WHOLE, __LINE__);

	/* An answer that does not go on is no reason to ask for ever */
	s_history.stuck = true;
	asks = s_history.asks;
	time_is(MIDNIGHT + HOUR + 1800, ZONE);
	CHECK_EQ(s_history.asks, asks + 1);
	s_history.stuck = false;
	controller->leave();
}

/* Whether that part of the page is there */
static void there(lv_obj_t *page, const char *name, bool yes, unsigned int line)
{
	lv_obj_t *obj = part(page, name);

	if (obj && lv_obj_is_hidden(obj) == yes) {
		printf("  FAIL %s:%u: %s is %sthere\n", __FILE__, line, name, yes ? "not " : "");
		test_failures++;
	}
}

static void says(lv_obj_t *page, const char *name, const char *text, unsigned int line)
{
	lv_obj_t *label = part(page, name);

	if (label && strcmp(lv_label_get_text(label), text)) {
		printf("  FAIL %s:%u: %s says \"%s\"\n", __FILE__, line, name,
		       lv_label_get_text(label));
		test_failures++;
	}
}

static const lv_font_t *font_of(lv_obj_t *page, const char *name)
{
	return lv_obj_get_style_text_font(part(page, name), LV_PART_MAIN);
}

/* The page in each state */
static void states(lv_obj_t *page)
{
	const lv_font_t *large;

	/* The clock never set, and no phone: the count and the ring, and on the others why not */
	s_history.status = DC_ENODATA;
	time_is(600, 0);
	steps_are(0, 8000, 0);
	CHECK_EQ(steps_desc.system->enter(), 0);
	run_for(20);
	says(page, "count", "0", __LINE__);
	says(page, "goal", "Goal 8,000", __LINE__);
	there(page, "goal", true, __LINE__);
	there(page, "reached", false, __LINE__);
	there(page, "hours_unset", true, __LINE__);
	there(page, "days_unset", true, __LINE__);
	there(page, "hours_chart", false, __LINE__);
	there(page, "days_chart", false, __LINE__);
	there(page, "legend", false, __LINE__);
	there(page, "most", false, __LINE__);
	there(page, "none", false, __LINE__);
	there(page, "mean", false, __LINE__);
	there(page, "days_none", false, __LINE__);
	large = font_of(page, "count");

	/* Nothing counts, as with a sensor that does not work: as a watch face shows it, and no
	 * goal of 0, neither here nor beside the days once the clock is set */
	there(page, "nothing", false, __LINE__);
	steps_are(0, 0, 0);
	there(page, "nothing", true, __LINE__);
	there(page, "count", false, __LINE__);
	there(page, "goal", false, __LINE__);
	there(page, "reached", false, __LINE__);
	s_history.status = DC_OK;
	s_history.count = 0;
	time_is(MIDNIGHT + 6 * HOUR, ZONE);
	there(page, "days_none", true, __LINE__);
	there(page, "legend", false, __LINE__);
	steps_are(0, 8000, 0);
	there(page, "nothing", false, __LINE__);
	there(page, "count", true, __LINE__);

	/* Set, and not walked */
	time_is(MIDNIGHT + 7 * HOUR, ZONE);
	there(page, "hours_unset", false, __LINE__);
	there(page, "days_unset", false, __LINE__);
	there(page, "hours_chart", true, __LINE__);
	there(page, "days_chart", true, __LINE__);
	there(page, "legend", true, __LINE__);
	there(page, "none", true, __LINE__);
	there(page, "days_none", true, __LINE__);
	there(page, "most", false, __LINE__);
	there(page, "mean", false, __LINE__);
	/* Nothing measures the way yet */
	there(page, "way", false, __LINE__);

	/* Walked, and over the goal */
	walked(MIDNIGHT - DAY + 9 * HOUR, 6000);
	walked(MIDNIGHT + 11 * HOUR, 12345);
	time_is(MIDNIGHT + 13 * HOUR, ZONE);
	steps_are(12345, 8000, 8260);
	says(page, "count", "12,345", __LINE__);
	CHECK(font_of(page, "count") != large);
	there(page, "goal", false, __LINE__);
	there(page, "reached", true, __LINE__);
	there(page, "none", false, __LINE__);
	there(page, "days_none", false, __LINE__);
	there(page, "most", true, __LINE__);
	there(page, "mean", true, __LINE__);
	there(page, "way", true, __LINE__);
	says(page, "way", "8.3 km", __LINE__);
	says(page, "most", "Most from 11:00 to 12:00 ", __LINE__);
	says(page, "mean", "9,173 a day on average", __LINE__);
	says(page, "h18", "18:00", __LINE__);
	says(page, "day0", "Thu", __LINE__);
	says(page, "day6", "Wed", __LINE__);
	locale("en", 1);
	says(page, "most", "Most from 11:00 to 12:00 PM", __LINE__);
	says(page, "h18", "6 PM", __LINE__);
	locale("zh", 1);
	says(page, "most", "上午11 时到 12 时走得最多", __LINE__);
	says(page, "h0", "午夜", __LINE__);
	says(page, "h12", "中午", __LINE__);
	says(page, "h18", "下午6时", __LINE__);
	says(page, "day0", "周四", __LINE__);
	says(page, "day6", "今天", __LINE__);
	says(page, "way", "8.3 公里", __LINE__);
	locale("zh", 0);
	says(page, "most", "11 时到 12 时走得最多", __LINE__);
	says(page, "mean", "平均每天 9,173 步", __LINE__);
	locale("en", 0);

	/* The goal raised over the count, and a new day */
	steps_are(12345, 15000, 0);
	there(page, "goal", true, __LINE__);
	there(page, "reached", false, __LINE__);
	time_is(MIDNIGHT + DAY, ZONE);
	steps_are(0, 15000, 0);
	says(page, "count", "0", __LINE__);
	CHECK(font_of(page, "count") == large);
	there(page, "none", true, __LINE__);
	there(page, "mean", true, __LINE__);
}

/*
 * A launch from the launcher: the page is built from the press on, and the pictures of the launch
 * are of it, long before the surface is entered. What it shows is today's by then, not that of the
 * visit before, and nothing is followed for it yet.
 */
static void launched(void)
{
	unsigned int before = followers();
	nav_token_t token;
	lv_obj_t *page;
	int rc = 0;

	s_history.count = 0;
	walked(MIDNIGHT + 2 * DAY + 9 * HOUR, 12345);
	time_is(MIDNIGHT + 2 * DAY + 10 * HOUR, ZONE);
	steps_are(12345, 12000, 0);
	token = nav_predict(steps_desc.name);
	CHECK(token != 0);
	CHECK_EQ(followers(), before);
	for (int i = 0; token && rc == 0 && i < 400; i++) {
		run_for(5);
		rc = nav_continue(token);
	}
	CHECK_EQ(rc, 1);
	page = nav_host(token);
	if (page) {
		says(page, "count", "12,345", __LINE__);
		there(page, "reached", true, __LINE__);
		there(page, "goal", false, __LINE__);
		says(page, "most", "Most from 9:00 to 10:00 ", __LINE__);
		says(page, "mean", "12,345 a day on average", __LINE__);
		says(page, "day6", "Fri", __LINE__);
	}
	/* The finger went on: it was never entered, and there is nothing to leave */
	nav_cancel(token);
	run_for(50);
	CHECK_EQ(followers(), before);
}

static int32_t place(lv_obj_t *page)
{
	return lv_obj_get_scroll_y(part(page, "pages"));
}

/* So many contacts of the crown, four a detent, and where that leads to */
static void turned(struct pm_page *base, int phases, int32_t to, unsigned int line)
{
	const struct wm_input ev = { .kind = WM_INPUT_CROWN_TURN,
				     .steps = phases / WM_CROWN_DETENT,
				     .phases = phases };

	CHECK(pm_page_turn(base, &ev));
	run_for(SETTLE_MS);
	if (place(pm_page_host(base)) != to) {
		printf("  FAIL %s:%u: at %d, not %d\n", __FILE__, line,
		       (int)place(pm_page_host(base)), (int)to);
		test_failures++;
	}
}

static void detents(struct pm_page *base, int n, int32_t to, unsigned int line)
{
	turned(base, n * WM_CROWN_DETENT, to, line);
}

/* How often something was drawn */
static void count_draw(lv_event_t *e)
{
	(*(unsigned int *)lv_event_get_user_data(e))++;
}

/* It moves as a picture (gui/scroll.h), also where two parts are in sight: the ring and the bars
 * are drawn into it once, a tile at a time, and not with each band of each frame, which takes
 * longer than the panel shows one */
static void as_a_picture(struct pm_page *base)
{
	lv_obj_t *ring = part(pm_page_host(base), "ring");
	lv_obj_t *bars = part(pm_page_host(base), "hours_bars");
	unsigned int rings = 0, charts = 0;

	CHECK(lv_obj_add_event_cb(ring, count_draw, LV_EVENT_DRAW_MAIN, &rings) != NULL);
	CHECK(lv_obj_add_event_cb(bars, count_draw, LV_EVENT_DRAW_MAIN, &charts) != NULL);
	/* The ring is out of sight at rest, where LVGL draws all that is in sight again */
	detents(base, 7, PART, __LINE__);
	CHECK(rings > 0 && rings <= 4);
	/* A frame brings a few rows of the chart at a time, and each is drawn once */
	CHECK(charts > 0 && charts <= 40);
	detents(base, -7, 0, __LINE__);
	CHECK(lv_obj_remove_event_cb(ring, count_draw));
	CHECK(lv_obj_remove_event_cb(bars, count_draw));
}

/* A finger that goes by dy, and rests before it lets go: the content stays where it was left */
static void dragged(lv_obj_t *page, int32_t dy)
{
	int32_t from = place(page), left;

	swipe(205, 280 - dy / 2, 0, dy, 10, 16, true);
	finger(100, 205, 280 - dy / 2 + dy, true);
	left = place(page);
	finger(16, 205, 280 - dy / 2 + dy, false);
	run_for(SETTLE_MS);
	CHECK_EQ(place(page), left);
	CHECK(LV_ABS(left - from + dy) <= 12);
}

/* Freely by crown and finger, to anywhere and not from part to part, and back from the ends */
static void moves(struct pm_page *base)
{
	lv_obj_t *page = pm_page_host(base), *hours = part(page, "hours");

	CHECK_EQ(place(page), 0);
	/* At the start the heading of the next part is in sight */
	CHECK_EQ(lv_obj_get_y(hours), PART);
	CHECK(lv_obj_get_height(part(page, "pages")) - PART >= 24);
	/* A detent is 56 px and one pulse, and a contact alone stays, too */
	test_plays_forget();
	detents(base, 1, DETENT, __LINE__);
	CHECK_EQ(test_plays(), 1);
	detents(base, 1, 2 * DETENT, __LINE__);
	CHECK_EQ(test_plays(), 2);
	turned(base, 1, 2 * DETENT + DETENT / 4, __LINE__);
	turned(base, -1, 2 * DETENT, __LINE__);
	/* A part is seven detents, and the last one has its heading at the top at the end */
	detents(base, 5, PART, __LINE__);
	detents(base, 7, 2 * PART, __LINE__);
	detents(base, 1, END, __LINE__);
	CHECK_EQ(lv_obj_get_y(part(page, "days")), END);
	detents(base, -3, END - 3 * DETENT, __LINE__);
	detents(base, -20, 0, __LINE__);
	test_plays_forget();
	as_a_picture(base);

	dragged(page, -100);
	dragged(page, -150);
	dragged(page, 60);
	/* A fast one goes on past a part, and one into an end comes back */
	swipe(205, 440, 0, -300, 5, 16, false);
	run_for(SETTLE_MS);
	CHECK(place(page) > PART);
	swipe(205, 440, 0, -300, 5, 16, false);
	run_for(SETTLE_MS);
	CHECK_EQ(place(page), END);
	detents(base, -20, 0, __LINE__);
	test_plays_forget();
}

void test_steps(void)
{
	lv_mem_monitor_t before = { 0 }, after = { 0 };
	unsigned int follow;

	s_history.id = 7;
	CHECK_EQ(dc_query_provide(&dc_health_history, on_history, NULL), DC_OK);
	locale("en", 0);
	topics();
	long_history();
	launched();

	follow = followers();
	for (int round = 0; round < 4; round++) {
		struct pm_page *base = pm_page_build(&steps_desc, "root");

		CHECK(base != NULL);
		if (base == NULL)
			return;
		pm_page_show(base);
		run_for(50);
		if (round == 0) {
			states(pm_page_host(base));
			moves(base);
			steps_desc.system->leave();
		}
		pm_page_drop(base);
		run_for(200);
		/* Nothing of it is left */
		CHECK_EQ(followers(), follow);
		lv_mem_monitor(round < 3 ? &before : &after);
	}
	/* By the pieces: the heap may cut the same ones a few bytes differently */
	CHECK_EQ(after.used_cnt, before.used_cnt);
}
