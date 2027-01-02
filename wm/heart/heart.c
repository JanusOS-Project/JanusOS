// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The heart rate, a system surface without application code (docs/architecture/heart-rate.md). The
 * page binds the rate itself to health/hr. What it needs to have made of something is here, on the
 * GUI thread, before a launch builds the page and between enter and leave: whether that rate is one
 * of now or how old it is, the hours of the day out of health/hr_history (rates.c) and the week's
 * resting rates out of health/hr_day, as series on topics of its own.
 *
 * While it is in front on a lit screen the sensor measures: the service is asked for that, and ends
 * it by itself in the dark. Nobody tells a surface of the dark, as it stays in front, so this
 * follows system/screen and asks again with each light.
 */

#include "heart.h"

#include "rates.h"

#include "datacenter/fields.h"
#include "datacenter/topics/health.h"
#include "datacenter/topics/system.h"
#include "datacenter/topics/time.h"
#include "gui/gui.h"
#include "osal/log.h"
#include "wm/display.h"

#include <stdbool.h>
#include <string.h>

LOG_MODULE_DECLARE(wm, CONFIG_JANUS_WM_LOG_LEVEL);

/* The screen stays lit for the first reading of a visit for so long at the most, each time it has
 * been dark anew */
#define WAIT_MS 45000
/* What is younger than that has come just now, in s */
#define JUST_S 60

/* How old the rate is that is not one of now */
enum age {
	AGE_NONE, /* Nothing to say: it is one of now, or there is none */
	AGE_JUST, /* Less than a minute */
	AGE_KNOWN, /* health/hr.at says */
	AGE_UNKNOWN, /* Nobody had set the clock, or it was set back since */
};

/* What there is to show of the day, and of the week */
enum shown {
	SHOWN_UNSET, /* There is no history: nobody has set the clock yet */
	SHOWN_NONE, /* No reading today, no resting rate this week */
	SHOWN_SOME, /* Readings; of the week, a day's, but not today's */
	SHOWN_TODAY, /* Of the week alone: today's as well */
};

struct now {
	/* An enum dc_hr_measure_state */
	uint8_t state;
	/* Beats a minute for the heart, 0 unless the rate is one of now */
	uint16_t pace;
	/* Whether there is a rate at all, and its enum age */
	uint8_t known, age;
	/* Whether to say what helps: it measures, and there has never been a reading */
	uint8_t hint;
};

struct hours {
	/* From the foot of the chart: where each hour's column begins and ends */
	uint16_t from[HISTORY_HOURS], to[HISTORY_HOURS];
	/* What its lines stand for, and how much a column as high as the chart is */
	uint16_t bottom, middle, top, full;
	/* The day's lowest and highest, and whether they are two */
	uint8_t low, high, range;
	/* An enum shown */
	uint8_t state;
};

struct week {
	/* From the foot of the chart. Two series, one over the other: today has a color of its
	 * own */
	uint16_t before[HISTORY_DAYS], today[HISTORY_DAYS];
	/* As those of the hours */
	uint16_t bottom, middle, top, full;
	/* Today's */
	uint8_t resting;
	/* Their weekdays, today's last, 0 is Sunday */
	uint8_t day0, day1, day2, day3, day4, day5, day6;
	/* An enum shown */
	uint8_t state;
};

static const struct dc_field now_fields[] = {
	DC_FIELD(struct now, state, DC_U8),   DC_FIELD(struct now, pace, DC_U16),
	DC_FIELD(struct now, known, DC_BOOL), DC_FIELD(struct now, age, DC_U8),
	DC_FIELD(struct now, hint, DC_BOOL),
};

static const struct dc_field hours_fields[] = {
	DC_FIELD(struct hours, from, DC_U16S),	DC_FIELD(struct hours, to, DC_U16S),
	DC_FIELD(struct hours, bottom, DC_U16), DC_FIELD(struct hours, middle, DC_U16),
	DC_FIELD(struct hours, top, DC_U16),	DC_FIELD(struct hours, full, DC_U16),
	DC_FIELD(struct hours, low, DC_U8),	DC_FIELD(struct hours, high, DC_U8),
	DC_FIELD(struct hours, range, DC_BOOL), DC_FIELD(struct hours, state, DC_U8),
};

static const struct dc_field week_fields[] = {
	DC_FIELD(struct week, before, DC_U16S), DC_FIELD(struct week, today, DC_U16S),
	DC_FIELD(struct week, bottom, DC_U16),	DC_FIELD(struct week, middle, DC_U16),
	DC_FIELD(struct week, top, DC_U16),	DC_FIELD(struct week, full, DC_U16),
	DC_FIELD(struct week, resting, DC_U8),	DC_FIELD(struct week, day0, DC_U8),
	DC_FIELD(struct week, day1, DC_U8),	DC_FIELD(struct week, day2, DC_U8),
	DC_FIELD(struct week, day3, DC_U8),	DC_FIELD(struct week, day4, DC_U8),
	DC_FIELD(struct week, day5, DC_U8),	DC_FIELD(struct week, day6, DC_U8),
	DC_FIELD(struct week, state, DC_U8),
};

DC_STATE_DEFINE(heart_now, "heart/now", struct now, now_fields);
DC_STATE_DEFINE(heart_hours, "heart/hours", struct hours, hours_fields);
DC_STATE_DEFINE(heart_week, "heart/week", struct week, week_fields);

enum follows {
	FOLLOWS_MEASURE,
	FOLLOWS_RATE,
	FOLLOWS_DAY,
	FOLLOWS_CLOCK,
	FOLLOWS_SCREEN,
	FOLLOWS
};
static dc_sub_t subs[FOLLOWS];

/* Runs while the screen is held for the first reading */
static lv_timer_t *wait;
/* There has been a reading in this visit */
static bool seen;
static bool lit;

static struct dc_health_hr_day day;
/* The history as last read; without one, nothing of hours counts */
static struct heart_hours hours;
static bool known;
/* When that was: a quarter of an hour since the epoch, and the offset from UTC; and whether a
 * reading has come since */
static uint32_t quarter;
static int offset;
static bool newer;

/* ---------------------------------------------------------------- what is shown */

static enum age age_of(uint32_t at)
{
	struct dc_time_clock now = { 0 };

	dc_read(&dc_time_clock, &now, sizeof(now));
	/* The clock is told by the minute, a reading of this one is ahead of it */
	if (!at || at > now.epoch + JUST_S)
		return AGE_UNKNOWN;
	return at + JUST_S > now.epoch ? AGE_JUST : AGE_KNOWN;
}

static void show_now(void)
{
	struct dc_health_hr_measure measure = { .state = DC_HR_IDLE };
	struct dc_health_hr rate = { 0 };
	struct now now = { 0 };

	dc_read(&dc_health_hr_measure, &measure, sizeof(measure));
	now.known = dc_read(&dc_health_hr, &rate, sizeof(rate)) == DC_OK;
	now.state = measure.state;
	/* Readings come, but none has: there is nothing that could be one of now */
	if (now.state == DC_HR_LIVE && !now.known)
		now.state = DC_HR_SEARCHING;
	if (now.state == DC_HR_LIVE)
		now.pace = rate.bpm;
	else if (now.known)
		now.age = (uint8_t)age_of(rate.at);
	now.hint = now.state == DC_HR_SEARCHING && !now.known;
	dc_publish(&heart_now, &now, sizeof(now));
}

static void show_hours(void)
{
	struct heart_range range = heart_range(hours.low, hours.high, HISTORY_HOURS), all;
	struct heart_axis axis;
	struct hours now = { .state = known ? SHOWN_NONE : SHOWN_UNSET };

	/* The service tells of the day at once, and of the quarter it is in when it is asked */
	all = heart_range((const uint8_t[]){ range.low, day.low },
			  (const uint8_t[]){ range.high, day.high }, 2);
	axis = heart_axis(all);
	now.bottom = axis.bottom;
	now.middle = axis.middle;
	now.top = axis.top;
	now.full = axis.top - axis.bottom;
	if (known && all.low) {
		now.state = SHOWN_SOME;
		now.low = all.low;
		now.high = all.high;
		now.range = all.low != all.high;
		for (size_t i = 0; i < HISTORY_HOURS; i++) {
			now.from[i] = heart_entry(&axis, hours.low[i]);
			now.to[i] = heart_entry(&axis, hours.high[i]);
		}
	}
	dc_publish(&heart_hours, &now, sizeof(now));
}

static void show_week(void)
{
	struct heart_range range = heart_range(day.resting, day.resting, HISTORY_DAYS);
	struct heart_axis axis = heart_axis(range);
	struct week now = { .bottom = axis.bottom,
			    .middle = axis.middle,
			    .top = axis.top,
			    .full = axis.top - axis.bottom,
			    .resting = day.resting[0] };
	uint8_t *const weekdays[HISTORY_DAYS] = { &now.day0, &now.day1, &now.day2, &now.day3,
						  &now.day4, &now.day5, &now.day6 };
	uint8_t today = wm_history_date_weekday(day.day);

	if (day.day)
		now.state = now.resting ? SHOWN_TODAY : range.low ? SHOWN_SOME : SHOWN_NONE;
	for (size_t ago = 0; ago < HISTORY_DAYS; ago++) {
		size_t i = HISTORY_DAYS - 1 - ago;

		(ago ? now.before : now.today)[i] = heart_entry(&axis, day.resting[ago]);
		*weekdays[i] = (uint8_t)((today + HISTORY_DAYS - ago) % HISTORY_DAYS);
	}
	dc_publish(&heart_week, &now, sizeof(now));
}

static void add(void *user, const void *buckets, size_t count)
{
	heart_hours_add(user, buckets, count);
}

/* Read the history of today anew. What fails is tried again with the next minute */
static void look(void)
{
	struct dc_time_clock now = { 0 };

	dc_read(&dc_time_clock, &now, sizeof(now));
	quarter = now.epoch / DC_HEALTH_BUCKET_S;
	offset = now.utc_offset_min;
	newer = false;
	heart_hours_begin(&hours, now.epoch, offset);
	known = wm_history_read(&dc_health_hr_history, wm_history_from(hours.today),
				sizeof(struct dc_health_hr_bucket), add, &hours);
	if (!known)
		heart_hours_begin(&hours, now.epoch, offset);
	show_hours();
}

/* ---------------------------------------------------------------- measuring */

/* Keep the screen lit for the first reading, or no longer */
static void hold(bool on)
{
	if (!wait)
		return;
	wm_display_watch(on);
	if (on) {
		lv_timer_reset(wait);
		lv_timer_resume(wait);
	} else {
		lv_timer_pause(wait);
	}
}

static void on_wait(lv_timer_t *timer)
{
	(void)timer;
	hold(false);
}

static void ask(uint8_t on)
{
	const struct dc_health_hr_live live = { .on = on };
	int rc = dc_call(&dc_health_hr_live, &live, sizeof(live), NULL, NULL, NULL, DC_NO_TIMEOUT,
			 NULL);

	if (rc != DC_OK)
		LOG_WRN("heart: nobody measures (%d)", rc);
}

static void begin(void)
{
	ask(1);
	if (!seen)
		hold(true);
}

static void on_measure(const struct dc_topic *topic, const void *data, void *user)
{
	uint8_t state = ((const struct dc_health_hr_measure *)data)->state;

	(void)topic;
	(void)user;
	seen = seen || state == DC_HR_LIVE;
	/* The reading is there, or none will come */
	if (state == DC_HR_LIVE || state == DC_HR_FAILED)
		hold(false);
	show_now();
}

static void on_rate(const struct dc_topic *topic, const void *data, void *user)
{
	(void)topic;
	(void)data;
	(void)user;
	newer = true;
	show_now();
}

static void on_day(const struct dc_topic *topic, const void *data, void *user)
{
	const struct dc_health_hr_day before = day;

	(void)topic;
	(void)user;
	day = *(const struct dc_health_hr_day *)data;
	show_week();
	if (day.day != before.day || day.low != before.low || day.high != before.high)
		look();
}

/* With each minute there may be a reading more in the hour it is */
static void on_clock(const struct dc_topic *topic, const void *data, void *user)
{
	const struct dc_time_clock *now = data;

	(void)topic;
	(void)user;
	show_now();
	if (!known || newer || now->epoch / DC_HEALTH_BUCKET_S != quarter ||
	    now->utc_offset_min != offset)
		look();
}

/* The service has ended it in the dark, and begins again only if it is asked */
static void on_screen(const struct dc_topic *topic, const void *data, void *user)
{
	bool on = ((const struct dc_system_screen *)data)->state == DC_SCREEN_ON;

	(void)topic;
	(void)user;
	if (on == lit)
		return;
	lit = on;
	if (on)
		begin();
	else
		hold(false);
}

/* ---------------------------------------------------------------- the surface */

/* All is there before the page is built, not a turn later */
static void prepare(void)
{
	memset(&day, 0, sizeof(day));
	dc_read(&dc_health_hr_day, &day, sizeof(day));
	show_now();
	show_week();
	look();
}

static void forget(void)
{
	for (size_t i = 0; i < FOLLOWS; i++) {
		dc_unsubscribe(subs[i]);
		subs[i] = NULL;
	}
}

static void leave(void)
{
	forget();
	hold(false);
	if (wait)
		lv_timer_delete(wait);
	wait = NULL;
	ask(0);
}

static int enter(void)
{
	static const struct {
		const struct dc_topic *topic;
		dc_notify_fn told;
	} followed[FOLLOWS] = {
		[FOLLOWS_MEASURE] = { &dc_health_hr_measure, on_measure },
		[FOLLOWS_RATE] = { &dc_health_hr, on_rate },
		[FOLLOWS_DAY] = { &dc_health_hr_day, on_day },
		[FOLLOWS_CLOCK] = { &dc_time_clock, on_clock },
		[FOLLOWS_SCREEN] = { &dc_system_screen, on_screen },
	};

	for (size_t i = 0; i < FOLLOWS; i++) {
		subs[i] = dc_subscribe(followed[i].topic, gui_dc_exec(), followed[i].told, NULL);
		if (!subs[i]) {
			LOG_ERR("heart: no memory for %s", followed[i].topic->name);
			forget();
			return -1;
		}
	}
	/* Without it the screen gets dark at its usual time */
	wait = lv_timer_create(on_wait, WAIT_MS, NULL);
	if (wait)
		lv_timer_pause(wait);
	/* Once more: nothing was followed since the launch began */
	prepare();
	seen = false;
	lit = true;
	begin();
	return 0;
}

static const struct apps_system controller = {
	.prepare = prepare,
	.enter = enter,
	.leave = leave,
};

static const struct dc_topic *const topics[] = { &heart_now, &heart_hours, &heart_week };

static const struct apps_page pages[] = {
	{ "root", "S:system/heart/root.xml" },
};

/* A launcher destination only, never a place of the root's strip, and only with the sensor */
const struct apps_desc heart_desc = {
	.name = "heart",
	.pages = pages,
	.npages = DC_ARRAY_SIZE(pages),
	.topics = topics,
	.ntopics = DC_ARRAY_SIZE(topics),
	.home = "root",
	.icon = "heart",
	.title = "@heart.title",
	.flags = APP_NO_ROOT,
	.system = &controller,
	.only_with = &dc_health_hr_measure,
};
