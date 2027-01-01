// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The watch test of Set on Settings' pages for a new time and a new date, docs/architecture/
 * system-surfaces.md, "Watch test", for the development RAM image of the HK10 Pro Max+ only
 * (-DJANUS_TEST_RAM_STEPS=settings_time_set), as steps of the watch step runner (watch_steps.h).
 * That image starts without the phones the watch is paired with, which would set the clock instead.
 * It is the one table that sets the watch's clock, which RAM cannot keep from it, and it puts the
 * clock right as the run ends, however that ends. The image cannot ask the host for the time, so
 * it is configured with how far the watch's clock is off, JANUS_TEST_RTC_CORRECTION, the host's
 * time less the watch's in seconds. Without it nothing here sets the clock: the one step logs a
 * reading of it, from which the host works the correction out.
 *
 * The clock is read from the RTC itself, not from the time service, as a second of it begins,
 * and each reading is logged with the uptime then, in ms. What was asked for is judged by such a
 * reading, whatever the service replied.
 */
#include "../watch_steps.h"

#include "gui/gui.h"
#include "osal/osal.h"
#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/rtc.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/timeutil.h>
#include <zephyr/sys/util.h>
#include <errno.h>

/* The lines go through main's log module, at main's level, as the runner's do */
LOG_MODULE_DECLARE(main, CONFIG_JANUS_MAIN_LOG_LEVEL);

#define NAME "settings time set test"

/* How long to look for a second's beginning: one second, and as much again for an RTC that is
 * busy for a moment */
#define READ_MS 2000

static const struct device *const s_rtc = DEVICE_DT_GET(DT_ALIAS(rtc));

/* A second of the RTC as it began */
struct reading {
	uint32_t epoch; /* the second, from 1970-01-01 00:00 UTC */
	uint32_t at; /* osal_time_ms() then */
};

/* The reading looked for: the second seen last, 0 before one, and until when to look */
static struct {
	bool on;
	uint32_t last;
	uint32_t until;
} s_look;

/* The clock as the run found it */
static struct reading s_first;

/* Look at the RTC until a second of it begins, and log that: 0 then, more than 0 to be called
 * again at the next turn of the gui thread, which this wakes, or less than 0 without one in time */
static int read_rtc(const char *what, struct reading *to)
{
	uint32_t now = osal_time_ms();
	struct rtc_time t;
	uint32_t epoch;
	int rc;

	if (!s_look.on) {
		s_look.on = true;
		s_look.last = 0;
		s_look.until = now + READ_MS;
	}
	rc = rtc_get_time(s_rtc, &t);
	if (rc == 0) {
		epoch = (uint32_t)timeutil_timegm64(rtc_time_to_tm(&t));
		if (s_look.last && epoch != s_look.last) {
			s_look.on = false;
			*to = (struct reading){ .epoch = epoch, .at = now };
			LOG_INF(NAME ": %s: the RTC at %u, uptime %u ms", what, epoch, now);
			return 0;
		}
		s_look.last = epoch;
	}
	if ((int32_t)(now - s_look.until) >= 0) {
		s_look.on = false;
		LOG_ERR(NAME ": %s: no reading of the RTC (%d)", what, rc);
		return rc ? rc : -ETIMEDOUT;
	}
	gui_wake();
	return 1;
}

static int read_first(void)
{
	return read_rtc("found", &s_first);
}

#ifndef JANUS_TEST_RTC_CORRECTION

static const struct ws_step s_steps[] = {
	{ .what = "read the rtc", .event = WS_ACTION, .action = read_first, .layer = "root" },
};

const struct ws_test ws_table = {
	.name = NAME,
	.steps = s_steps,
	.nsteps = ARRAY_SIZE(s_steps),
};

#else

/* Window management's own header, as page_close.c has it */
#include "../../../wm/overlay/notice.h"
#include "apps/apps.h"
#include "datacenter/datacenter.h"
#include "datacenter/fields.h"
#include "datacenter/topics/time.h"
#include "gui/text.h"
#include "lvgl.h"
#include "wm/page_manager.h"
#include <stdlib.h>
#include <string.h>
#include <zephyr/sys/printk.h>

/* How long the time service may take to reply */
#define REPLY_MS 2000
/* How many times to set the clock right before giving up */
#define TRIES	 3
#define DAY_S	 86400

/* The parts of a date and time: the fields of time/clock and of preferences/edit, and the Pickers
 * of the two pages, by the same names */
static const char *const names[] = { "year", "month", "day", "hour", "minute" };

enum {
	YEAR,
	MONTH,
	DAY,
	HOUR,
	MINUTE,
	PARTS
};
BUILD_ASSERT(ARRAY_SIZE(names) == PARTS);

struct moment {
	int part[PARTS];
};

/* The edit as the clock left it, and what it must be after the turn: what Set sets */
static struct moment s_want;
/* When Set's window opened, and when its notice was first there: the clock was set in between */
static uint32_t s_tapped, s_noticed;
/* The clock after Set, the time's and then the date's, and the offset of the first from UTC */
static struct reading s_test, s_dated;
static int s_offset;

static bool same(const struct moment *a, const struct moment *b)
{
	return !memcmp(a, b, sizeof(*a));
}

/* A field of a topic's value, or -1 */
static int field(const struct dc_topic *topic, const char *name)
{
	const struct dc_field *f = dc_field_find(topic, name);
	uint32_t data[16];
	int64_t v;

	if (!f || topic->size > sizeof(data) || dc_read(topic, data, topic->size) != DC_OK ||
	    dc_field_get_int(f, data, &v) != DC_OK) {
		return -1;
	}
	return (int)v;
}

static struct moment moment_of(const struct dc_topic *topic)
{
	struct moment m;

	for (size_t i = 0; i < PARTS; i++) {
		m.part[i] = field(topic, names[i]);
	}
	return m;
}

/* preferences/edit, the first of Settings' state topics */
static const struct dc_topic *edit_topic(void)
{
	return apps_lookup("preferences")->topics[0];
}

/* Whether the edit is the clock's time, as it is until a Picker changes it and once it is set */
static bool follows(void)
{
	struct moment edit = moment_of(edit_topic()), now = moment_of(&dc_time_clock);

	return edit.part[YEAR] >= 0 && same(&edit, &now);
}

/* The page's Pickers on the edit and the edit on what the turn makes of it; it goes into the
 * note */
static bool shown(char *note, size_t size)
{
	struct moment edit = moment_of(edit_topic());
	lv_obj_t *page = pm_settle();
	unsigned pickers = 0;
	char text[8];

	snprintk(note, size, "%04d-%02d-%02d %02d:%02d", edit.part[YEAR], edit.part[MONTH],
		 edit.part[DAY], edit.part[HOUR], edit.part[MINUTE]);
	for (size_t i = 0; page && i < PARTS; i++) {
		lv_obj_t *picker = lv_obj_find_by_name(page, names[i]);

		if (!picker) {
			continue;
		}
		lv_roller_get_selected_str(picker, text, sizeof(text));
		if (edit.part[i] != atoi(text)) {
			return false;
		}
		pickers++;
	}
	return pickers && same(&edit, &s_want);
}

/* A page as it opens, on the clock's time */
static bool opened(char *note, size_t size)
{
	s_want = moment_of(edit_topic());
	return shown(note, size) && follows();
}

/* The hour an option on, and on the other page the day: both go round their ends, and so neither
 * changes another part */
static bool hour_on(char *note, size_t size)
{
	s_want.part[HOUR] = (s_want.part[HOUR] + 1) % 24;
	return shown(note, size);
}

static bool day_on(char *note, size_t size)
{
	s_want.part[DAY] = s_want.part[DAY] % field(edit_topic(), "max_day") + 1;
	return shown(note, size);
}

/* The notice's text, of the one there is on the top layer, or NULL */
static const char *notice_text(void)
{
	lv_obj_t *view = lv_obj_find_by_name(lv_layer_top(), "notice");
	lv_obj_t *label = view ? lv_obj_find_by_name(view, "text") : NULL;

	return label ? lv_label_get_text(label) : NULL;
}

/* The middle of Set, noting when it is tapped */
static bool set_button(int *x, int *y)
{
	lv_obj_t *page = pm_settle(), *set = page ? lv_obj_find_by_name(page, "set") : NULL;
	lv_area_t a;

	if (!set || !lv_obj_is_visible(set)) {
		return false;
	}
	lv_obj_get_coords(set, &a);
	*x = (a.x1 + a.x2) / 2;
	*y = (a.y1 + a.y2) / 2;
	s_tapped = osal_time_ms();
	return true;
}

/* The reply has come: the notice says that the clock is not set, or that it is, with the edit
 * following it again, and is not the one of the Set before */
static bool replied(void)
{
	const char *text = notice_text();

	if (!text || (!strcmp(text, gui_tr("settings.time_set")) && !follows())) {
		return false;
	}
	s_noticed = osal_time_ms();
	return true;
}

/* It is set: the notice says so, and time/clock is on the first parts of what was asked for and
 * the edit on it; the notice's text, which is what the reply was, goes into the note */
static bool is_set(size_t first, size_t parts, char *note, size_t size)
{
	const char *text = notice_text();
	struct moment now = moment_of(&dc_time_clock);

	snprintk(note, size, "%04d-%02d-%02d %02d:%02d \"%s\"", now.part[YEAR], now.part[MONTH],
		 now.part[DAY], now.part[HOUR], now.part[MINUTE], text ? text : "-");
	return text && !strcmp(text, gui_tr("settings.time_set")) &&
	       !memcmp(&now.part[first], &s_want.part[first], parts * sizeof(now.part[0])) &&
	       follows();
}

static bool time_is_set(char *note, size_t size)
{
	return is_set(YEAR, PARTS, note, size);
}

/* The time of day went on, and its minute may be the next one by now */
static bool date_is_set(char *note, size_t size)
{
	return is_set(YEAR, HOUR, note, size);
}

static int read_test(void)
{
	return read_rtc("after Set", &s_test);
}

static int read_dated(void)
{
	return read_rtc("after the date's Set", &s_dated);
}

/* The beginning of a minute of local time in UTC, with the offset the clock has now */
static int64_t utc_of(const struct moment *m)
{
	struct tm tm = {
		.tm_year = m->part[YEAR] - 1900,
		.tm_mon = m->part[MONTH] - 1,
		.tm_mday = m->part[DAY],
		.tm_hour = m->part[HOUR],
		.tm_min = m->part[MINUTE],
	};

	return timeutil_timegm64(&tm) - field(&dc_time_clock, "utc_offset_min") * 60;
}

/* The RTC has what Set set: that minute's beginning, at a moment from the tap to the notice, and
 * the time since, to a second, as an RTC may keep the fraction of one it had */
static bool rtc_is_set(char *note, size_t size)
{
	int64_t set = utc_of(&s_want);
	int past = (int)(s_test.epoch - set);
	int least = (int)(s_test.at - s_noticed), most = (int)(s_test.at - s_tapped);

	s_offset = field(&dc_time_clock, "utc_offset_min");
	snprintk(note, size, "%d s past, set %d to %d ms before", past, least, most);
	/* Any other clock is far off, too far for its milliseconds */
	return past >= 0 && past <= 60 && past * 1000 >= least - 1000 && past * 1000 <= most + 1000;
}

/* The RTC has the new date, and the time of day as it would be without it: what went by since the
 * reading before, but for the part of a second that a date's Set drops and the one an RTC keeps */
static bool rtc_is_dated(char *note, size_t size)
{
	struct tm tm;
	time_t utc = (time_t)s_dated.epoch + field(&dc_time_clock, "utc_offset_min") * 60;
	time_t was = (time_t)s_test.epoch + s_offset * 60;
	int32_t passed = (int32_t)(s_dated.at - s_test.at), off;

	gmtime_r(&utc, &tm);
	off = (int32_t)((utc % DAY_S - was % DAY_S) * 1000) - passed;
	snprintk(note, size, "%04d-%02d-%02d, the time of day %d ms off", tm.tm_year + 1900,
		 tm.tm_mon + 1, tm.tm_mday, off);
	return tm.tm_year + 1900 == s_want.part[YEAR] && tm.tm_mon + 1 == s_want.part[MONTH] &&
	       tm.tm_mday == s_want.part[DAY] && abs(off) <= 2000;
}

/* What puts the clock right */
static struct {
	enum {
		FIX_NOTHING,
		FIX_WAIT, /* for a second of the host's time to begin, to set the clock to it */
		FIX_REPLY,
		FIX_READ,
	} stage;
	unsigned tries;
	uint32_t last; /* the second waited in, 0 before it */
	int status; /* the reply, 1 before it */
} s_fix;

/* The host's time now, to the second */
static uint32_t host_time(void)
{
	return s_first.epoch + (osal_time_ms() - s_first.at) / 1000 +
	       (uint32_t)(JANUS_TEST_RTC_CORRECTION);
}

static void fix_replied(int status, const void *result, void *user)
{
	ARG_UNUSED(result);
	ARG_UNUSED(user);
	s_fix.status = status;
	gui_wake();
}

/* The first reading, if it and the correction make a time from the image's configuration, less
 * what two hosts may differ by, to a day after it. Any other is a correction with the wrong sign
 * or for a clock that has been set since, and the run then ends before it sets anything */
static int read_and_check(void)
{
	uint32_t host;
	int rc;

	if (!s_look.on) {
		LOG_INF(NAME ": the correction is %d s", JANUS_TEST_RTC_CORRECTION);
	}
	rc = read_first();
	if (rc) {
		return rc;
	}
	host = host_time();
	if (host < JANUS_TEST_CONFIGURED - 60 || host > JANUS_TEST_CONFIGURED + DAY_S) {
		LOG_ERR(NAME ": that makes it %u, not within a day after %u: measure it again",
			host, JANUS_TEST_CONFIGURED);
		return -ERANGE;
	}
	s_fix.stage = FIX_WAIT;
	return 0;
}

/* The clock put right, by the first reading, the uptime since and the correction, and read again:
 * to a second it must be what was asked for */
static int put_right(void)
{
	struct dc_time_set to = { .epoch = host_time() };
	struct reading now;
	int rc, off;

	switch (s_fix.stage) {
	case FIX_WAIT:
		if (!s_fix.last) {
			s_fix.last = to.epoch;
		}
		if (to.epoch == s_fix.last) {
			gui_wake();
			return 1;
		}
		s_fix.last = 0;
		s_fix.status = 1;
		s_fix.tries++;
		s_fix.stage = FIX_REPLY;
		rc = dc_call(&dc_time_set, &to, sizeof(to), gui_dc_exec(), fix_replied, NULL,
			     REPLY_MS, NULL);
		if (rc != DC_OK) {
			fix_replied(rc, NULL, NULL);
		}
		return 1;
	case FIX_REPLY:
		if (s_fix.status > 0) {
			return 1;
		}
		LOG_INF(NAME ": the clock put right, the reply %d", s_fix.status);
		/* A new look, whatever the steps were reading as they were stopped */
		s_look.on = false;
		s_fix.stage = FIX_READ;
		gui_wake();
		return 1;
	case FIX_READ:
		rc = read_rtc("put right", &now);
		if (rc > 0) {
			return rc;
		}
		off = rc ? 0 : (int)(now.epoch - host_time());
		if (!rc && abs(off) <= 1) {
			return 0;
		}
		LOG_ERR(NAME ": the clock is not right (%d), off by %d s, try %u of %u", rc, off,
			s_fix.tries, TRIES);
		if (s_fix.tries == TRIES) {
			return -EIO;
		}
		s_fix.stage = FIX_WAIT;
		gui_wake();
		return 1;
	default:
		LOG_INF(NAME ": the clock left as it was found");
		return 0;
	}
}

/* The middle of Settings' cell, where a finger taps it */
static bool settings_cell(int *x, int *y)
{
	return ws_launcher_icon(WS_SETTINGS, x, y);
}

/* Date & Time in front, whose list alone has the crown */
#define LIST(what_, event_)                                                                     \
	.what = (what_), .event = (event_), .layer = "app", .front = "preferences", .depth = 2, \
	.target = "list", .label = "title", .text = "Date & Time"

/* One of its pages in front, title_ "Time" or "Date", target_ the Picker the crown turns */
#define PAGE(what_, event_, title_, target_, check_)                                            \
	.what = (what_), .event = (event_), .layer = "app", .front = "preferences", .depth = 3, \
	.target = (target_), .label = "title", .text = (title_), .any_value = true,             \
	.check = (check_)

static const struct ws_step s_steps[] = {
	/* 1: the clock as it is, without which nothing is set */
	{ .what = "read the rtc", .event = WS_ACTION, .action = read_and_check, .layer = "root" },
	/* 2 to 6: General, the last row of Settings' root, and Date & Time there */
	{ .what = "face crown press",
	  .event = WS_PRESS,
	  .taker = "root",
	  .layer = "launcher",
	  .front = ws_none },
	{ .what = "tap settings",
	  .event = WS_TAP,
	  .at = settings_cell,
	  .layer = "launched",
	  .front = "preferences",
	  .target = "list",
	  .label = "title",
	  .text = "Settings" },
	WS_TO_GENERAL("Settings", "General"),
	{ LIST("tap date & time", WS_TAP), .id = "datetime" },
	/* 7, 8: the page for the time on the clock's, and an hour on, by a detent */
	{ PAGE("tap time", WS_TAP, "Time", "hour", opened), .id = "time", .until = follows },
	{ PAGE("hour +1", WS_TURN, "Time", "hour", hour_on), .contacts = WS_DETENTS(1),
	  .taker = "app", .pulse = "detent" },
	/* 9, 10: Set, and what the RTC has then, also if the reply was that it is not set */
	{ LIST("tap set", WS_TAP), .at = set_button, .until = replied, .check = time_is_set,
	  .settle_ms = REPLY_MS + 2000 },
	{ LIST("read the rtc again", WS_ACTION), .action = read_test, .check = rtc_is_set },
	/* 11 to 14: the page for the date, a day on, and the same */
	{ PAGE("tap date", WS_TAP, "Date", "day", opened), .id = "date", .until = follows },
	{ PAGE("day +1", WS_TURN, "Date", "day", day_on), .contacts = WS_DETENTS(1), .taker = "app",
	  .pulse = "detent" },
	{ LIST("tap set again", WS_TAP), .at = set_button, .until = replied, .check = date_is_set,
	  .settle_ms = REPLY_MS + 2000 },
	{ LIST("read the rtc a last time", WS_ACTION), .action = read_dated,
	  .check = rtc_is_dated },
};

const struct ws_test ws_table = {
	.name = NAME,
	.steps = s_steps,
	.nsteps = ARRAY_SIZE(s_steps),
	.finish = put_right,
};

#endif /* JANUS_TEST_RTC_CORRECTION */
