// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Count steps and find wrist gestures in the motion stream, independently of the heart rate sensor.
 */
#ifdef CONFIG_JANUS_MOTION
#include "health/activity.h"
#include "health/motion.h"
#ifdef CONFIG_JANUS_MOTION_OUTCOME
#include "health/outcome.h"
#endif
#include "health/sitting.h"
#include "health/steps.h"
#include "health/wrist.h"
#include "datacenter/topics/power.h"
#include "datacenter/topics/system.h"

#include "datacenter/topics/health.h"
#include "osal/log.h"
#include "osal/time.h"
#ifdef CONFIG_JANUS_POWER_MONITOR
#include "trace/power.h"
#endif

LOG_MODULE_DECLARE(svc_health, CONFIG_JANUS_SVC_HEALTH_LOG_LEVEL);

static struct step_stream stream;
/* activity_steps() knows that there is something that counts */
static bool counting;
static struct wrist wrist;
static struct dc_health_lower sent;
static bool outstanding;
/* The watch was on the charger at the last batch that knew */
static bool charger;
/* The last "health/turn" was not its end, and no raise has followed */
static bool turning;

static void cancel_lower(void)
{
	if (!outstanding)
		return;
	sent.cancel = 1;
#ifdef CONFIG_JANUS_POWER_TRACE
	pmon_gesture(PMON_CANCELLED, sent.at_ms);
#endif
	dc_publish(&dc_health_lower, &sent, sizeof(sent));
	outstanding = false;
}

/* What a batch leaves of a turn. One that begins and ends within it is nobody's business */
static void tell_turn(bool on, uint32_t ms)
{
	const struct dc_health_turn turn = { .at_ms = ms, .over = !on };

	if (on == turning)
		return;
	turning = on;
	dc_publish(&dc_health_turn, &turn, sizeof(turn));
#ifdef CONFIG_JANUS_MOTION_STATS
	LOG_INF("turn %sat=%u", on ? "" : "over ", ms);
#endif
}

void motion_forget(void)
{
	if (wrist_forget(&wrist) == WRIST_TURN_OVER)
		tell_turn(false, osal_time_ms());
}

/* Whether the watch was on the charger at the batch before and is not now */
static bool left_charger(void)
{
	struct dc_power_battery battery;
	bool before = charger;

	if (dc_read(&dc_power_battery, &battery, sizeof(battery)) != DC_OK ||
	    battery.supply == DC_SUPPLY_UNKNOWN)
		return false;
	charger = battery.supply == DC_SUPPLY_EXTERNAL;
	return before && !charger;
}

bool motion_consume(const struct motion_sample *samples, unsigned count, uint32_t first,
		    enum motion_boundary boundary)
{
	struct dc_system_screen screen;
	struct dc_power_profile profile;
	struct dc_health_lower lower = { 0 };
	bool lowering = false, turns = turning;
	uint32_t turn_ms = first;
	uint32_t walked_ms = stream.walked_ms;
	bool dark, enabled;
	unsigned steps;

	steps = steps_feed(&stream, samples, count, boundary != MOTION_CONTINUE);
	/* Once without any, so that the day starts with a count of 0 */
	if (steps != 0 || !counting)
		activity_steps(steps);
	counting = true;
	sitting_motion(stream.walked_ms - walked_ms, samples, count);
#ifdef CONFIG_JANUS_MOTION_STATS
	if (steps != 0)
		LOG_INF("steps=%u counted=%u", stream.total, steps);
#endif
	enabled = dc_read(&dc_system_screen, &screen, sizeof(screen)) == DC_OK &&
		  dc_read(&dc_power_profile, &profile, sizeof(profile)) == DC_OK && profile.wrist;
	dark = enabled && screen.state != DC_SCREEN_ON;
	if (!enabled || dark || boundary != MOTION_CONTINUE)
		cancel_lower();
	/* A watch that lay on the charger looks like an arm that rested for as long. But who takes
	 * it off there to put it on is up.
	 */
	if (left_charger()) {
		raise_awake(&wrist.raise);
#ifdef CONFIG_JANUS_MOTION_OUTCOME
		outcome_worn(first);
#endif
	}
	for (unsigned i = 0; i < count; i++) {
		uint32_t ms = first + i * MOTION_SAMPLE_MS;
		enum wrist_event event = wrist_sample(&wrist, &samples[i], ms, enabled, dark,
						      i ? MOTION_CONTINUE : boundary);

		if (outstanding && ms - sent.at_ms >= 500)
			outstanding = false;
		if (!wrist_away(&wrist)) {
			cancel_lower();
			lowering = false;
		}
		if (event == WRIST_RAISE) {
			const struct dc_health_raise raise = { .at_ms = ms };

#if defined(CONFIG_JANUS_POWER_TRACE) || defined(CONFIG_JANUS_USAGE)
			pmon_gesture(PMON_RAISED, ms);
#endif
			dc_publish(&dc_health_raise, &raise, sizeof(raise));
#ifdef CONFIG_JANUS_MOTION_STATS
			LOG_INF("raise at=%u", ms);
#endif
			dark = false;
			/* The raise itself says that the turn is over */
			turns = turning = false;
		} else if (event == WRIST_TURN || event == WRIST_TURN_OVER) {
			turns = event == WRIST_TURN;
			turn_ms = ms;
		} else if (event == WRIST_LOWER || event == WRIST_BACK) {
			lower.put_back = event == WRIST_BACK;
			lower.since_ms = lower.put_back ? wrist.back_ms : wrist.since_ms;
			lower.at_ms = ms;
			lowering = true;
		}
	}
	tell_turn(turns, turn_ms);
	/* A delayed FIFO may already contain a return to the viewing pose. */
	if (lowering && wrist_away(&wrist)) {
		sent = lower;
#ifdef CONFIG_JANUS_POWER_TRACE
		pmon_gesture(PMON_LOWERED, sent.at_ms);
#endif
		outstanding = dc_publish(&dc_health_lower, &sent, sizeof(sent)) == DC_OK;
#ifdef CONFIG_JANUS_MOTION_STATS
		LOG_INF("lower at=%u back=%u", lower.at_ms, lower.put_back);
#endif
	}
	/* Long walking batches resume as soon as the gesture is decided. */
	return enabled && wrist_following(&wrist);
}
#endif
