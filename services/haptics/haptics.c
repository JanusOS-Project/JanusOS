// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The haptics service: haptics/play on the system work queue, the only owner of the vibration
 * motor (docs/architecture/input.md, "Haptics service"). The backend switches the motor
 * (haptics_hw.h); the timing and suppression rules are here.
 *
 * Requests, screen and battery notifications, the feedback switch and the one delayed work item,
 * which ends a pulse or expires a remembered start, all run on the system work queue, one at a
 * time, so the state below needs no lock. A dropped request is answered at once and never kept:
 * it can neither extend a pulse nor start one later. Nothing sleeps here.
 */
#include "haptics/haptics.h"
#include "haptics/haptics_hw.h"

#include "core/svc.h"

#include "datacenter/datacenter.h"
#include "datacenter/topics/haptics.h"
#include "datacenter/topics/power.h"
#include "datacenter/topics/system.h"
#include "osal/osal.h"
#include "osal/log.h"
#ifdef CONFIG_JANUS_USAGE
#include "trace/usage.h"
#endif

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

LOG_MODULE_DECLARE(svc, CONFIG_JANUS_SVC_LOG_LEVEL);

#define INTERVAL_MS CONFIG_JANUS_HAPTICS_INTERVAL_MS

/* What the crown gives ends before the next may start. An alert may run longer, and until it ends
 * nothing else starts. The backend checks the driver's own limit */
_Static_assert(CONFIG_JANUS_HAPTICS_DETENT_MS <= INTERVAL_MS,
	       "the detent pulse must not be longer than the interval");
_Static_assert(CONFIG_JANUS_HAPTICS_EDGE_MS <= INTERVAL_MS,
	       "the edge pulse must not be longer than the interval");

struct pattern {
	const char *name;
	uint32_t on_ms;
};

static const struct pattern s_patterns[] = {
	{ "detent", CONFIG_JANUS_HAPTICS_DETENT_MS },
	{ "edge", CONFIG_JANUS_HAPTICS_EDGE_MS },
	{ "alert", CONFIG_JANUS_HAPTICS_ALERT_MS },
};

/*
 * The one delayed work item, in one of two roles (on_stop): while a pulse runs, its end; once
 * the pulse is over, the expiry of the remembered start. It is scheduled exactly while a pulse
 * runs or a start is remembered, and to schedule it again is to move it from one role to the
 * other. Only the system work queue schedules, cancels and runs it.
 */
static osal_work_t s_stop;
/* The motor was started and not stopped since */
static bool s_running;
/* A start has succeeded and is not expired yet, the last one at s_last_ms */
static bool s_started;
static uint32_t s_last_ms;
/* Stopping failed twice: the motor may run, and nothing starts it again until a restart */
static bool s_fault;
/* Feedback allowed, as the switch last set it */
static bool s_enabled = true;

bool haptics_in_time(uint32_t now, uint32_t at_ms, bool started, uint32_t last_ms,
		     uint32_t interval_ms)
{
	uint32_t age = now - at_ms;

	if (age >= interval_ms)
		return false;
	/* age is below interval_ms, so the sum does not overflow for intervals below 2^31 ms */
	return !started || now - last_ms >= interval_ms + age;
}

/* The pattern named, NUL-terminated within the arguments' array, or NULL */
static const struct pattern *find(const struct dc_haptics_play *a)
{
	if (memchr(a->pattern, '\0', sizeof(a->pattern)) == NULL)
		return NULL;
	for (size_t i = 0; i < DC_ARRAY_SIZE(s_patterns); i++) {
		if (strcmp(a->pattern, s_patterns[i].name) == 0)
			return &s_patterns[i];
	}
	return NULL;
}

/*
 * Whether feedback may play now: allowed by the switch, the screen on and the battery normal or
 * low, from the latest published states. A state never published forbids it.
 */
static bool allowed(void)
{
	struct dc_system_screen screen;
	struct dc_power_battery battery;

	return s_enabled && dc_read(&dc_system_screen, &screen, sizeof(screen)) == DC_OK &&
	       screen.state == DC_SCREEN_ON &&
	       dc_read(&dc_power_battery, &battery, sizeof(battery)) == DC_OK &&
	       (battery.level == DC_BATTERY_OK || battery.level == DC_BATTERY_LOW);
}

/*
 * Stop the motor, once more if that fails. The driver has dropped its time limit by then, so
 * after a second failure the motor may run on: report it, and start nothing until a restart.
 */
static void motor_stop(void)
{
	int rc = haptics_hw_stop();

	if (rc != 0) {
		LOG_WRN("cannot stop the vibration motor (%d), trying again", rc);
		rc = haptics_hw_stop();
	}
	s_running = false;
#ifdef CONFIG_JANUS_USAGE
	if (rc == 0)
		usage_set(USAGE_MOTOR, 0);
#endif
	if (rc != 0 && !s_fault) {
		s_fault = true;
		LOG_ERR("cannot stop the vibration motor (%d): no haptic feedback until restart",
			rc);
	}
}

/*
 * Leave the start to be forgotten once two intervals have passed since it: by then even the
 * youngest request from the interval it blocks has expired. s_stop is scheduled for that moment,
 * or the start is forgotten at once if the pulse ended that late. The motor is not touched.
 */
static void expire(void)
{
	uint32_t now = osal_time_ms();

	if (now - s_last_ms < 2 * INTERVAL_MS)
		osal_work_schedule(s_stop, s_last_ms + 2 * INTERVAL_MS - now);
	else
		s_started = false;
}

/* s_stop: the end of the running pulse, which then leaves its start to expire; or that expiry */
static void on_stop(void *arg)
{
	(void)arg;
	if (!s_running) {
		s_started = false;
		return;
	}
	motor_stop();
	expire();
}

/*
 * Cut a running pulse short: its stop is cancelled, the start still expires on time, and
 * nothing is replayed later
 */
static void cut(void)
{
	if (!s_running)
		return;
	osal_work_cancel(s_stop);
	motor_stop();
	expire();
}

/* system/screen or power/battery changed: a pulse that may no longer play stops at once */
static void on_state(const struct dc_topic *t, const void *data, void *user)
{
	(void)t;
	(void)data;
	(void)user;
	if (!allowed())
		cut();
}

/* On the system work queue only (haptics.h): the change is complete when this returns */
void haptics_set_enabled(bool on)
{
	s_enabled = on;
	if (!on)
		cut();
}

/*
 * haptics/play's outcome: the checks in the order of docs/architecture/input.md, then one start.
 * A failed start charges no interval.
 */
static int play(const struct dc_haptics_play *a)
{
	const struct pattern *p = find(a);
	uint32_t now = osal_time_ms();
	int rc;

	if (p == NULL)
		return DC_EINVAL;
	if (!haptics_in_time(now, a->at_ms, s_started, s_last_ms, INTERVAL_MS) || s_running ||
	    !allowed())
		return DC_EBUSY;
	if (s_fault || !haptics_hw_ready())
		return DC_ENOENT;
	rc = haptics_hw_start();
	if (rc != 0) {
		LOG_WRN("cannot start the vibration motor (%d)", rc);
		/* The output may have switched all the same, with no time limit */
		motor_stop();
		return DC_ENOENT;
	}
	/* The interval counts from the start the backend confirmed, not from the call before it */
	s_running = true;
	s_started = true;
	s_last_ms = osal_time_ms();
#ifdef CONFIG_JANUS_USAGE
	usage_set(USAGE_MOTOR, 1);
#endif
	/* A pending expiry, if any, becomes this pulse's end */
	osal_work_schedule(s_stop, p->on_ms);
	haptics_hw_started(p->name);
	return DC_OK;
}

/* Replies once on every path, whether or not the caller waits for it */
static void on_play(dc_call_t call, const void *args, void *user)
{
	(void)user;
	dc_reply(call, play(args), NULL);
}

int haptics_start(void)
{
	dc_exec_t ex = svc_system_ex();

	s_stop = osal_work_create(svc_system_q(), on_stop, NULL);
	if (s_stop == NULL) {
		LOG_INF("out of memory");
		return -1;
	}
	if (dc_subscribe(&dc_system_screen, ex, on_state, NULL) == NULL ||
	    dc_subscribe(&dc_power_battery, ex, on_state, NULL) == NULL ||
	    dc_command_handle(&dc_haptics_play, ex, on_play, NULL) != DC_OK) {
		LOG_ERR("cannot handle %s", dc_haptics_play.name);
		return -1;
	}
	if (!haptics_hw_ready())
		LOG_WRN("no vibration motor: %s answers DC_ENOENT", dc_haptics_play.name);
#ifdef CONFIG_JANUS_USAGE
	else
		usage_set(USAGE_MOTOR, 0);
#endif
	return 0;
}
