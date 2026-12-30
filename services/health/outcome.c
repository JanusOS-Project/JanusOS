// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Between the motion collector and its consumer. The gestures are taken from their topics, after
 * the consumer has published them, on an executor that this thread drives itself.
 */
#ifdef CONFIG_JANUS_MOTION_OUTCOME
#include "health/outcome.h"
#include "health/motion.h"

#include "datacenter/topics/health.h"
#include "datacenter/topics/power.h"
#include "datacenter/topics/system.h"
#include "osal/irq.h"
#include "osal/log.h"
#include "osal/time.h"

#include <stddef.h>

LOG_MODULE_DECLARE(svc_health, CONFIG_JANUS_SVC_HEALTH_LOG_LEVEL);

static struct outcome_watcher *watchers;
static dc_exec_t gestures, screens;
/* When the screen changed first since the collector looked at it, with changed set */
static uint32_t changed_ms;
static bool changed;
static uint32_t steps;

void outcome_watch(struct outcome_watcher *w)
{
	w->wrist = w->screen = -1;
	w->next = watchers;
	watchers = w;
}

static void tell(enum outcome_kind kind, uint32_t ms, uint16_t value, uint32_t extra)
{
	for (struct outcome_watcher *w = watchers; w; w = w->next)
		w->tell(kind, ms, value, extra);
}

static void on_raise(const struct dc_topic *t, const void *data, void *user)
{
	const struct dc_health_raise *raise = data;

	(void)t;
	(void)user;
	tell(OUTCOME_RAISE, raise->at_ms, 0, 0);
}

static void on_lower(const struct dc_topic *t, const void *data, void *user)
{
	const struct dc_health_lower *lower = data;

	(void)t;
	(void)user;
	if (lower->cancel)
		tell(OUTCOME_CANCEL, lower->at_ms, 0, 0);
	else
		tell(OUTCOME_LOWER, lower->at_ms, lower->put_back, lower->since_ms);
}

static void on_turn(const struct dc_topic *t, const void *data, void *user)
{
	const struct dc_health_turn *turn = data;

	(void)t;
	(void)user;
	tell(OUTCOME_TURN, turn->at_ms, !turn->over, 0);
}

/* Nothing to do on delivery: look() reads the screen, and the kick has told when it changed */
static void on_screen(const struct dc_topic *t, const void *data, void *user)
{
	(void)t;
	(void)data;
	(void)user;
}

static void no_kick(void *user)
{
	(void)user;
}

/* On the thread that publishes the screen's state, as it does */
static void screen_kick(void *user)
{
	osal_irq_state_t lock = osal_irq_lock();

	(void)user;
	if (!changed)
		changed_ms = osal_time_ms();
	changed = true;
	osal_irq_unlock(lock);
}

/*
 * What motion_consume() is about to see. It reads the same topics right after this, and nothing
 * that publishes them runs before this thread waits again.
 */
static void look(uint32_t first)
{
	struct dc_system_screen screen;
	struct dc_power_profile profile;
	uint32_t when = first;
	osal_irq_state_t lock;
	int on = 0, wrist;

	dc_exec_run(screens);
	lock = osal_irq_lock();
	if (changed)
		when = changed_ms;
	changed = false;
	osal_irq_unlock(lock);
	if (dc_read(&dc_system_screen, &screen, sizeof(screen)) == DC_OK)
		on = screen.state == DC_SCREEN_ON;
	wrist = dc_read(&dc_power_profile, &profile, sizeof(profile)) == DC_OK && profile.wrist;
	for (struct outcome_watcher *w = watchers; w; w = w->next) {
		if (wrist != w->wrist)
			w->tell(OUTCOME_WRIST, first, (uint16_t)wrist, 0);
		if (on != w->screen)
			w->tell(OUTCOME_SCREEN, first, (uint16_t)on, w->screen < 0 ? first : when);
		w->wrist = wrist;
		w->screen = on;
	}
}

void outcome_steps(uint32_t n)
{
	steps += n;
}

void outcome_worn(uint32_t ms)
{
	tell(OUTCOME_WORN, ms, 1, 0);
}

bool outcome_consume(const struct motion_sample *samples, unsigned count, uint32_t first,
		     enum motion_boundary boundary)
{
	bool following;

	for (struct outcome_watcher *w = watchers; w; w = w->next)
		w->batch(samples, count, first, boundary);
	look(first);
	steps = 0;
	following = motion_consume(samples, count, first, boundary);
	dc_exec_run(gestures);
	if (steps)
		tell(OUTCOME_STEPS, first + (count - 1) * MOTION_SAMPLE_MS, (uint16_t)steps, 0);
	return following;
}

int outcome_start(void)
{
	gestures = dc_exec_create(no_kick, NULL);
	screens = dc_exec_create(screen_kick, NULL);
	if (gestures == NULL || screens == NULL ||
	    dc_subscribe(&dc_health_raise, gestures, on_raise, NULL) == NULL ||
	    dc_subscribe(&dc_health_lower, gestures, on_lower, NULL) == NULL ||
	    dc_subscribe(&dc_health_turn, gestures, on_turn, NULL) == NULL ||
	    dc_subscribe(&dc_system_screen, screens, on_screen, NULL) == NULL) {
		LOG_ERR("cannot watch the wrist and the screen");
		return -1;
	}
	return 0;
}
#endif
