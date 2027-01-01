// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Steps, a system surface without application code (docs/architecture/steps.md). The page binds the
 * count and the goal to health/steps itself. What it needs to have made of something is here, on
 * the GUI thread, before a launch builds the page and between enter and leave: whether the goal is
 * reached and whether anything counts at all, and the hours and the days out of health/history
 * (buckets.c), as series on topics of its own.
 */

#include "steps.h"

#include "buckets.h"
#include "datacenter/fields.h"
#include "datacenter/topics/health.h"
#include "datacenter/topics/time.h"
#include "gui/gui.h"
#include "osal/log.h"

#include <stdbool.h>

LOG_MODULE_DECLARE(wm, CONFIG_JANUS_WM_LOG_LEVEL);

/* Buckets asked for at a time: a week has some 25 times as many at the most */
#define PAGE_BUCKETS 32
/* From here on a count has five digits, for which the page has a smaller font */
#define WIDE_FROM 10000

/* What there is to show of the history */
enum shown {
	SHOWN_UNSET, /* There is none: nobody has set the clock yet */
	SHOWN_NONE, /* No steps in this time */
	SHOWN_STEPS,
};

struct today {
	/* Whether there are as many steps as the goal */
	uint8_t reached;
	/* Whether the count takes the smaller font */
	uint8_t wide;
	/* Whether something counts: health/steps is there, always with a goal */
	uint8_t counted;
};

struct hours {
	uint16_t values[STEPS_HOURS];
	/* The value of a full bar, and half of it */
	uint32_t full, half;
	/* The hour with the most steps, and the one after it */
	uint8_t from, to;
	/* An enum shown */
	uint8_t state;
};

struct days {
	/* Two series, one over the other: today has a color of its own */
	uint16_t before[STEPS_DAYS], today[STEPS_DAYS];
	uint32_t full, goal, mean;
	/* Their weekdays, today's last, 0 is Sunday */
	uint8_t day0, day1, day2, day3, day4, day5, day6;
	/* An enum shown */
	uint8_t state;
};

static const struct dc_field today_fields[] = {
	DC_FIELD(struct today, reached, DC_BOOL),
	DC_FIELD(struct today, wide, DC_BOOL),
	DC_FIELD(struct today, counted, DC_BOOL),
};

static const struct dc_field hours_fields[] = {
	DC_FIELD(struct hours, values, DC_U16S), DC_FIELD(struct hours, full, DC_U32),
	DC_FIELD(struct hours, half, DC_U32),	 DC_FIELD(struct hours, from, DC_U8),
	DC_FIELD(struct hours, to, DC_U8),	 DC_FIELD(struct hours, state, DC_U8),
};

static const struct dc_field days_fields[] = {
	DC_FIELD(struct days, before, DC_U16S), DC_FIELD(struct days, today, DC_U16S),
	DC_FIELD(struct days, full, DC_U32),	DC_FIELD(struct days, goal, DC_U32),
	DC_FIELD(struct days, mean, DC_U32),	DC_FIELD(struct days, day0, DC_U8),
	DC_FIELD(struct days, day1, DC_U8),	DC_FIELD(struct days, day2, DC_U8),
	DC_FIELD(struct days, day3, DC_U8),	DC_FIELD(struct days, day4, DC_U8),
	DC_FIELD(struct days, day5, DC_U8),	DC_FIELD(struct days, day6, DC_U8),
	DC_FIELD(struct days, state, DC_U8),
};

DC_STATE_DEFINE(steps_today, "steps/today", struct today, today_fields);
DC_STATE_DEFINE(steps_hours, "steps/hours", struct hours, hours_fields);
DC_STATE_DEFINE(steps_days, "steps/days", struct days, days_fields);

static dc_sub_t clock_sub, steps_sub;
static struct dc_health_steps steps;
/* The history as last read; without one, nothing of sums counts */
static struct steps_sums sums;
static bool known;
/* When that was: a quarter of an hour since the epoch, and the offset from UTC */
static uint32_t quarter;
static int offset;

/* As a series holds it */
static uint16_t entry(uint32_t value)
{
	return (uint16_t)LV_MIN(value, UINT16_MAX);
}

static void show_today(void)
{
	const struct today now = {
		.reached = steps.goal && steps.steps >= steps.goal,
		.wide = steps.steps >= WIDE_FROM,
		.counted = steps.goal != 0,
	};

	dc_publish(&steps_today, &now, sizeof(now));
}

static void show_hours(void)
{
	int best = steps_best_hour(&sums);
	struct hours now = { .state = best >= 0 ? SHOWN_STEPS : SHOWN_NONE };

	if (known) {
		for (size_t i = 0; i < STEPS_HOURS; i++)
			now.values[i] = entry(sums.hours[i]);
		now.full = steps_scale(best >= 0 ? sums.hours[best] : 0);
		now.half = now.full / 2;
		if (best >= 0) {
			now.from = (uint8_t)best;
			now.to = (uint8_t)((best + 1) % STEPS_HOURS);
		}
	} else {
		now.state = SHOWN_UNSET;
	}
	dc_publish(&steps_hours, &now, sizeof(now));
}

static void show_days(void)
{
	struct days now = { .goal = steps.goal, .full = steps.goal, .state = SHOWN_UNSET };
	uint8_t *const weekdays[STEPS_DAYS] = { &now.day0, &now.day1, &now.day2, &now.day3,
						&now.day4, &now.day5, &now.day6 };

	if (known) {
		now.mean = steps_mean(&sums);
		now.state = SHOWN_NONE;
		for (size_t i = 0; i < STEPS_DAYS; i++) {
			uint16_t value = entry(sums.days[i]);

			if (value)
				now.state = SHOWN_STEPS;
			now.full = LV_MAX(now.full, value);
			(i < STEPS_DAYS - 1 ? now.before : now.today)[i] = value;
			*weekdays[i] = steps_weekday(&sums, i);
		}
	}
	dc_publish(&steps_days, &now, sizeof(now));
}

/*
 * Add up the history from the first of the days on, a page at a time. False if there is none, or
 * if it did not stay the same one on the way: lost, or shortened by a clock set back.
 */
static bool add_up(void)
{
	struct {
		struct dc_health_history head;
		struct dc_health_bucket buckets[PAGE_BUCKETS];
	} page;
	uint32_t from = steps_sums_from(&sums), id = 0;

	for (;;) {
		if (dc_query(&dc_health_history, &from, sizeof(from), &page, sizeof(page), NULL) !=
		    DC_OK)
			return false;
		if (id && page.head.id != id)
			return false;
		id = page.head.id;
		steps_sums_add(&sums, page.buckets, LV_MIN(page.head.count, PAGE_BUCKETS));
		if (!page.head.more)
			return true;
		if (page.head.next <= from)
			return false;
		from = page.head.next;
	}
}

/* Read the history anew. What fails is tried again with the next minute */
static void look(const struct dc_time_clock *now)
{
	quarter = now->epoch / DC_HEALTH_BUCKET_S;
	offset = now->utc_offset_min;
	steps_sums_begin(&sums, now->epoch, offset);
	known = add_up();
	if (!known)
		steps_sums_begin(&sums, now->epoch, offset);
	show_hours();
	show_days();
}

static void on_clock(const struct dc_topic *topic, const void *data, void *user)
{
	const struct dc_time_clock *now = data;

	(void)topic;
	(void)user;
	if (!known || now->epoch / DC_HEALTH_BUCKET_S != quarter || now->utc_offset_min != offset)
		look(now);
}

/*
 * Fewer steps than before: a day has begun, or the clock was set back and the service has only now
 * dropped what is in the future since. Without a history the first word of one may be this.
 */
static void on_steps(const struct dc_topic *topic, const void *data, void *user)
{
	const struct dc_health_steps before = steps;
	struct dc_time_clock now;

	(void)topic;
	(void)user;
	steps = *(const struct dc_health_steps *)data;
	show_today();
	if ((!known || steps.steps < before.steps) &&
	    dc_read(&dc_time_clock, &now, sizeof(now)) == DC_OK)
		look(&now);
	else if (steps.goal != before.goal)
		show_days();
}

static void leave(void)
{
	dc_unsubscribe(clock_sub);
	dc_unsubscribe(steps_sub);
	clock_sub = steps_sub = NULL;
}

/* All is there before the page is built, not a turn later */
static void prepare(void)
{
	struct dc_time_clock now = { 0 };

	dc_read(&dc_health_steps, &steps, sizeof(steps));
	show_today();
	dc_read(&dc_time_clock, &now, sizeof(now));
	look(&now);
}

static int enter(void)
{
	clock_sub = dc_subscribe(&dc_time_clock, gui_dc_exec(), on_clock, NULL);
	steps_sub = dc_subscribe(&dc_health_steps, gui_dc_exec(), on_steps, NULL);
	if (!clock_sub || !steps_sub) {
		LOG_ERR("steps: no memory for the topics");
		leave();
		return -1;
	}
	/* Once more: nothing was followed since the launch began */
	prepare();
	return 0;
}

static const struct apps_system controller = {
	.prepare = prepare,
	.enter = enter,
	.leave = leave,
};

static const struct dc_topic *const topics[] = { &steps_today, &steps_hours, &steps_days };

static const struct apps_page pages[] = {
	{ "root", "S:system/steps/root.xml" },
};

/* A launcher destination only, never a place of the root's strip */
const struct apps_desc steps_desc = {
	.name = "steps",
	.pages = pages,
	.npages = DC_ARRAY_SIZE(pages),
	.topics = topics,
	.ntopics = DC_ARRAY_SIZE(topics),
	.home = "root",
	.icon = "steps",
	.title = "@steps.title",
	.flags = APP_NO_ROOT,
	.system = &controller,
};
