// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The reminder to get up: what the rules in sit.c are told at each time/clock, and health/sat.
 * docs/architecture/alerts.md, "The reminder to get up".
 *
 * Nothing is measured for it and nothing wakes the watch: the motion stream leaves here how long
 * there was a walk and how the watch lay last, the clock's minute looks at it. While the chip
 * sleeps because nothing moves, no batch comes, and the watch lies as the last one said.
 */
#include "health/sitting.h"

#include "core/svc.h"
#include "health/activity.h"
#include "health/sit.h"

#include "datacenter/datacenter.h"
#include "datacenter/topics/health.h"
#include "datacenter/topics/power.h"
#include "datacenter/topics/settings.h"
#include "datacenter/topics/time.h"
#include "osal/log.h"
#include "osal/osal.h"

#include <stdbool.h>
#include <stdlib.h>

LOG_MODULE_DECLARE(svc_health, CONFIG_JANUS_SVC_HEALTH_LOG_LEVEL);

/* How the watch lies is the mean of a batch's last samples: half a second of them */
#define POSE_SAMPLES 25U
/*
 * In mg, about a degree. A watch on a table comes back to the same place after a knock at it, far
 * nearer than this; an arm that moved does not.
 */
#define POSE_SAME 20
/*
 * An arm moves that is half of this from a batch's mean, or all of it from the mean of the batch
 * before, in mg, and counts as moving for so long after that. A hand that types stays below it, one
 * that is on its way somewhere does not.
 */
#define MOVE_MG 100
#define MOVE_MS 5000U
/* Of a sensor that only counts: 100 steps are a minute of walking */
#define STEP_MS 600U

/* What is down to the next comment is written by whatever measures and read at each minute */
static osal_mutex_t s_lock;
/* Something measures: without it nobody knows of a walk, and nobody is reminded */
static bool s_measures;
/* How long there was a walk since the last look */
static uint32_t s_walked_ms;
/* How the watch lay last, once there is a stream */
static struct motion_sample s_pose;
static bool s_posed;
/* When the arm moved last, by the uptime, if it did yet */
static uint32_t s_moved_ms;
static bool s_moved;

/* The rest on the system work queue */
static struct sit s_sit;
/* The uptime of the last look, and how the watch has lain since it was seen to move last */
static uint32_t s_looked_ms;
static struct motion_sample s_rest;
/* The latest reading of a sensor that counts, and when it was */
static uint32_t s_count, s_count_ms;
static bool s_counted;

static bool is_within(const struct motion_sample *a, const struct motion_sample *b, int mg)
{
	return abs(a->x - b->x) <= mg && abs(a->y - b->y) <= mg && abs(a->z - b->z) <= mg;
}

void sitting_motion(uint32_t walked_ms, const struct motion_sample *samples, unsigned count)
{
	struct {
		int32_t x, y, z;
	} sum = { 0 };
	unsigned n = count < POSE_SAMPLES ? count : POSE_SAMPLES;
	struct motion_sample pose = { 0 };
	bool moves = false;

	for (unsigned i = count - n; i < count; i++) {
		sum.x += samples[i].x;
		sum.y += samples[i].y;
		sum.z += samples[i].z;
	}
	if (n > 0) {
		pose.x = (int16_t)(sum.x / (int32_t)n);
		pose.y = (int16_t)(sum.y / (int32_t)n);
		pose.z = (int16_t)(sum.z / (int32_t)n);
	}
	for (unsigned i = 0; i < count; i++)
		moves = moves || !is_within(&samples[i], &pose, MOVE_MG / 2);
	osal_mutex_lock(s_lock, OSAL_WAIT_FOREVER);
	s_measures = true;
	s_walked_ms += walked_ms;
	if (n > 0) {
		/* A turn slower than a batch too */
		moves = moves || (s_posed && !is_within(&pose, &s_pose, MOVE_MG));
		s_pose = pose;
		s_posed = true;
	}
	if (moves) {
		s_moved = true;
		s_moved_ms = osal_time_ms();
	}
	osal_mutex_unlock(s_lock);
}

bool sitting_pose(struct motion_sample *pose)
{
	bool posed;

	osal_mutex_lock(s_lock, OSAL_WAIT_FOREVER);
	*pose = s_pose;
	posed = s_posed;
	osal_mutex_unlock(s_lock);
	return posed;
}

bool sitting_same(const struct motion_sample *a, const struct motion_sample *b)
{
	return is_within(a, b, POSE_SAME);
}

bool sitting_moves(void)
{
	bool moves;

	osal_mutex_lock(s_lock, OSAL_WAIT_FOREVER);
	moves = s_moved && osal_time_ms() - s_moved_ms < MOVE_MS;
	osal_mutex_unlock(s_lock);
	return moves;
}

void sitting_counter(uint32_t count)
{
	uint32_t now = osal_time_ms();
	/* A smaller reading is a sensor that has started again, as in activity_counter() */
	uint32_t steps = count >= s_count ? count - s_count : count;
	uint32_t ms = now - s_count_ms;

	if (steps < ms / STEP_MS)
		ms = steps * STEP_MS;
	osal_mutex_lock(s_lock, OSAL_WAIT_FOREVER);
	s_measures = true;
	/* Nobody knows when the steps of the first reading were */
	if (s_counted)
		s_walked_ms += ms;
	osal_mutex_unlock(s_lock);
	s_count = count;
	s_count_ms = now;
	s_counted = true;
}

/* s_lock held. Whether the watch lies as it did when it was seen to move last */
static bool is_still(void)
{
	bool still = s_posed && sitting_same(&s_pose, &s_rest);

	if (!still)
		s_rest = s_pose;
	return still;
}

bool sitting_on_charger(const struct dc_power_battery *b)
{
	return b->supply == DC_SUPPLY_EXTERNAL || b->charging == DC_CHARGE_CHARGING ||
	       b->charging == DC_CHARGE_FULL;
}

static bool is_charging(void)
{
	struct dc_power_battery b;

	return dc_read(&dc_power_battery, &b, sizeof(b)) == DC_OK && sitting_on_charger(&b);
}

static void on_clock(const struct dc_topic *t, const void *data, void *user)
{
	const struct dc_time_clock *c = data;
	uint32_t now = osal_time_ms();
	struct sit_minute m = {
		.ms = now - s_looked_ms,
		.minute = (uint16_t)(c->hour * 60 + c->minute),
		.clock_set = activity_clock_set(),
		.charging = is_charging(),
	};
	struct dc_health_sat sat;
	bool measures;

	(void)t;
	(void)user;
	osal_mutex_lock(s_lock, OSAL_WAIT_FOREVER);
	measures = s_measures;
	m.walked_ms = s_walked_ms;
	m.still = is_still();
	s_walked_ms = 0;
	osal_mutex_unlock(s_lock);
	s_looked_ms = now;
	if (!measures)
		return;
	sat.minutes = sit_look(&s_sit, &m);
	if (sat.minutes != 0)
		dc_publish(&dc_health_sat, &sat, sizeof(sat));
}

static void on_settings(const struct dc_topic *t, const void *data, void *user)
{
	(void)t;
	(void)user;
	sit_set(&s_sit, data);
}

int sitting_start(void)
{
	s_lock = osal_mutex_create();
	s_looked_ms = osal_time_ms();
	if (s_lock == NULL ||
	    dc_subscribe(&dc_settings_sit, svc_system_ex(), on_settings, NULL) == NULL ||
	    dc_subscribe(&dc_time_clock, svc_system_ex(), on_clock, NULL) == NULL) {
		LOG_ERR("cannot remind anybody to get up");
		return -1;
	}
	return 0;
}
