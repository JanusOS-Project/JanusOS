// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The watch test of Settings' pages for a new date and a new time, docs/architecture/
 * system-surfaces.md, "Watch test", for the development RAM image of the HK10 Pro Max+ only
 * (-DJANUS_TEST_RAM_STEPS=settings_datetime), as steps of the watch step runner (watch_steps.h).
 * That image starts without the phones the watch is paired with: Date & Time has a row for each of
 * the two, whoever sets the clock of the watch otherwise. Each page is opened by its row, over the
 * list's in General, and must show the watch's clock. The test then gives the edit a value of its
 * own, as the pages' Pickers would, so that every window after it has one value to show: each field
 * chosen by a tap and turned, round both of its ends or past one, and the day brought down to the
 * last of a February.
 * Cancel, the chevron, an edge swipe and a crown press leave the pages, each with a changed edit,
 * and the next must open on the clock again. Nothing here sets the clock: Set is not tapped.
 */
#include "../watch_steps.h"

#include "apps/apps.h"
#include "datacenter/datacenter.h"
#include "datacenter/fields.h"
#include "datacenter/topics/time.h"
#include "lvgl.h"
#include "runtime/abi.h"
#include "wm/page_manager.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <zephyr/sys/printk.h>
#include <zephyr/sys/util.h>

/* The parts of a date and time: the fields of time/clock and of preferences/edit, and the Pickers
 * of the two pages, by the same names */
static const char *const names[] = { "year", "month", "day", "hour", "minute" };

enum {
	HOUR = 3
};

struct moment {
	int part[ARRAY_SIZE(names)];
};

/* The edit the test gives a page, and the event of each part's Picker */
static const struct {
	const char *event, *value;
} given[] = {
	{ "setYear", "2028" }, { "setMonth", "1" },   { "setDay", "31" },
	{ "setHour", "10" },   { "setMinute", "59" },
};

/* What a page opened on */
static struct moment s_opened;

static bool same(const struct moment *a, const struct moment *b)
{
	return !memcmp(a, b, sizeof(*a));
}

/* A topic's value, by the names of the parts */
static bool read_moment(const struct dc_topic *topic, struct moment *m)
{
	uint32_t data[16];
	int64_t v;

	if (topic->size > sizeof(data) || dc_read(topic, data, topic->size) != DC_OK) {
		return false;
	}
	for (size_t i = 0; i < ARRAY_SIZE(names); i++) {
		const struct dc_field *f = dc_field_find(topic, names[i]);

		if (!f || dc_field_get_int(f, data, &v) != DC_OK) {
			return false;
		}
		m->part[i] = (int)v;
	}
	return true;
}

/* preferences/edit, the first of Settings' state topics */
static bool read_edit(struct moment *m)
{
	const struct apps_desc *settings = apps_lookup("preferences");

	return settings && settings->ntopics && read_moment(settings->topics[0], m);
}

/* Whether the edit is the clock's time, as it is until a Picker changes it */
static bool follows(void)
{
	struct moment edit, now;

	return read_edit(&edit) && read_moment(&dc_time_clock, &now) && same(&edit, &now);
}

/* follows(), with enough left of the clock's minute for the step after this one. Until that has
 * changed the page the edit rightly goes on with the clock, and its minute would be the next. A
 * wait for the new minute has to end before the window does */
static bool follows_on(void)
{
	struct dc_time_clock now;

	return follows() && dc_read(&dc_time_clock, &now, sizeof(now)) == DC_OK &&
	       osal_time_ms() - now.minute_uptime_ms < 58000;
}

/* The page's Pickers against the edit, which goes into the note */
static bool shown(char *note, size_t size)
{
	lv_obj_t *page = pm_settle();
	struct moment edit, on_page;
	unsigned pickers = 0;
	char text[8];

	if (!read_edit(&edit)) {
		snprintk(note, size, "no edit");
		return false;
	}
	snprintk(note, size, "%04d-%02d-%02d %02d:%02d", edit.part[0], edit.part[1], edit.part[2],
		 edit.part[3], edit.part[4]);
	on_page = edit;
	for (size_t i = 0; page && i < ARRAY_SIZE(names); i++) {
		lv_obj_t *picker = lv_obj_find_by_name(page, names[i]);

		if (picker) {
			lv_roller_get_selected_str(picker, text, sizeof(text));
			on_page.part[i] = atoi(text);
			pickers++;
		}
	}
	return pickers && same(&edit, &on_page) && !ws_missing();
}

/* A page as it opens, on the clock's time */
static bool opened(char *note, size_t size)
{
	return shown(note, size) && follows() && read_edit(&s_opened);
}

/* The hour an option on from what the page opened on, and nothing else: not the minute either,
 * should the clock's have changed since */
static bool changed(char *note, size_t size)
{
	struct moment edit, want = s_opened;

	want.part[HOUR] = (want.part[HOUR] + 1) % 24;
	return shown(note, size) && read_edit(&edit) && same(&edit, &want);
}

/* Date & Time, with neither page open: the edit is the clock's time */
static bool dropped(char *note, size_t size)
{
	struct moment edit = { 0 };
	bool ok = follows() && read_edit(&edit);

	snprintk(note, size, "%04d-%02d-%02d %02d:%02d", edit.part[0], edit.part[1], edit.part[2],
		 edit.part[3], edit.part[4]);
	return ok;
}

/* The five Pickers' events, each as its onChange publishes it */
static int give(void)
{
	const struct apps_desc *settings = apps_lookup("preferences");

	for (size_t i = 0; i < ARRAY_SIZE(given); i++) {
		struct rtm_event event = { 0 };

		strncpy(event.callback, given[i].event, sizeof(event.callback) - 1);
		strncpy(event.user_data, given[i].value, sizeof(event.user_data) - 1);
		if (!settings || dc_publish(settings->events, &event, sizeof(event)) != DC_OK) {
			return -EIO;
		}
	}
	return 0;
}

static bool is_given(void)
{
	struct moment edit;

	if (!read_edit(&edit)) {
		return false;
	}
	for (size_t i = 0; i < ARRAY_SIZE(given); i++) {
		if (edit.part[i] != atoi(given[i].value)) {
			return false;
		}
	}
	return true;
}

/* The middle of Settings' cell, where a finger taps it */
static bool settings_cell(int *x, int *y)
{
	return ws_launcher_icon(WS_SETTINGS, x, y);
}

/* Date & Time in front, which its list alone has the crown of, and no edit */
#define LIST(what_, event_)                                                                     \
	.what = (what_), .event = (event_), .layer = "app", .front = "preferences", .depth = 2, \
	.target = "list", .label = "title", .text = "Date & Time", .until = follows,            \
	.check = dropped

/* One of its pages in front, title_ "Date" or "Time", target_ the Picker the crown turns */
#define PAGE(what_, event_, title_, target_, check_)                                            \
	.what = (what_), .event = (event_), .layer = "app", .front = "preferences", .depth = 3, \
	.target = (target_), .label = "title", .text = (title_), .check = (check_)

/* The page for the time opened by its row, the hour chosen, and the one for the date, the day */
#define OPEN_TIME(what_)                                                                \
	{ PAGE(what_, WS_TAP, "Time", "hour", opened), .id = "time", .any_value = true, \
	  .until = follows_on }
#define OPEN_DATE(what_)                                                               \
	{ PAGE(what_, WS_TAP, "Date", "day", opened), .id = "date", .any_value = true, \
	  .until = follows_on }

/* The edit given while a page is open, whose Picker in use then has that value */
#define GIVE(what_, title_, id_, value_)                                                 \
	{ PAGE(what_, WS_ACTION, title_, id_, shown), .action = give, .until = is_given, \
	  .value = (value_) }

/* A field chosen by a tap, which leaves its value */
#define CHOOSE(what_, title_, id_, value_) \
	{ PAGE(what_, WS_TAP, title_, id_, shown), .id = (id_), .value = (value_) }

/* The field in use turned by so many options, each of which is felt as it comes to the middle, but
 * for those that pass too fast */
#define TURN(what_, options_, title_, id_, value_)  \
	{ PAGE(what_, WS_TURN, title_, id_, shown), \
	  .contacts = WS_OPTIONS(options_),         \
	  .taker = "app",                           \
	  .value = (value_),                        \
	  .pulse = "detent",                        \
	  .several = (options_) > 1 || (options_) < -1 }

/* The hour turned by one detent, which brings one option, on a page the test has not given a
 * value */
#define CHANGE(what_)                                                               \
	{ PAGE(what_, WS_TURN, "Time", "hour", changed), .contacts = WS_DETENTS(1), \
	  .taker = "app", .any_value = true, .pulse = "detent" }

/* A press of the crown that leaves the launcher or the face on top, no destination in front */
#define PRESS(what_, taker_, layer_, view_) \
	{ .what = (what_),                  \
	  .event = WS_PRESS,                \
	  .taker = (taker_),                \
	  .layer = (layer_),                \
	  .front = ws_none,                 \
	  .view = (view_) }

static const struct ws_step s_steps[] = {
	/* 1, 2: the launcher, and a tap on Settings' cell */
	PRESS("face crown press", "root", "launcher", 0),
	{ .what = "tap settings",
	  .event = WS_TAP,
	  .at = settings_cell,
	  .layer = "launched",
	  .front = "preferences",
	  .target = "list",
	  .label = "title",
	  .text = "Settings" },
	/* 3 to 5: General, the last row of the root, and Date & Time, by its row there */
	WS_TO_GENERAL("Settings", "General"),
	{ LIST("tap date & time", WS_TAP), .id = "datetime" },
	/* 6, 7: the page for the time, on the clock's, then on 2028-01-31 10:59 */
	OPEN_TIME("tap time"),
	GIVE("give", "Time", "hour", 10),
	/* 8 to 10: the hour, chosen as the page opened, on, round its end and back */
	TURN("hour +1", 1, "Time", "hour", 11),
	TURN("hour +13", 13, "Time", "hour", 0),
	TURN("hour -1", -1, "Time", "hour", 23),
	/* 11 to 13: the minute */
	CHOOSE("tap minute", "Time", "minute", 59),
	TURN("minute +1", 1, "Time", "minute", 0),
	TURN("minute -1", -1, "Time", "minute", 59),
	/* 14: Cancel */
	{ LIST("tap cancel", WS_TAP), .id = "cancel" },
	/* 15, 16: the page for the date, on the clock's, then on 2028-01-31 */
	OPEN_DATE("tap date"),
	GIVE("give again", "Date", "day", 31),
	/* 17 to 19: the month, to February */
	CHOOSE("tap month", "Date", "month", 1),
	TURN("month -1", -1, "Date", "month", 12),
	TURN("month +2", 2, "Date", "month", 2),
	/* 20 to 22: the day, 31 before, on the last there is, and round it */
	CHOOSE("tap day", "Date", "day", 29),
	TURN("day +1", 1, "Date", "day", 1),
	TURN("day -1", -1, "Date", "day", 29),
	/* 23 to 26: the year, over years of 28 days in February */
	CHOOSE("tap year", "Date", "year", 2028),
	TURN("year +1", 1, "Date", "year", 2029),
	TURN("year -30", -30, "Date", "year", 2099),
	TURN("year +1", 1, "Date", "year", 2000),
	/* 27, 28: the day the first of them left, and the one 2000 has more */
	CHOOSE("tap day again", "Date", "day", 28),
	TURN("day +1", 1, "Date", "day", 29),
	/* 29: the chevron */
	{ LIST("tap back", WS_TAP), .id = "back" },
	/* 30 to 32: the edge swipe */
	OPEN_TIME("open for swipe"),
	CHANGE("hour +1"),
	{ LIST("edge swipe", WS_EDGE_SWIPE) },
	/* 33 to 35: the press, a launched destination's back: the launcher as it was under
	 * Settings, whose icon is in the middle */
	OPEN_TIME("open for press"),
	CHANGE("hour +1"),
	PRESS("page crown press", "app", "launcher", 2),
	/* 36: the face */
	PRESS("launcher crown press", "launcher", "root", 0),
};

const struct ws_test ws_table = {
	.name = "settings datetime test",
	.steps = s_steps,
	.nsteps = ARRAY_SIZE(s_steps),
};
