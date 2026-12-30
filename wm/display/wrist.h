/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Translate health events without exposing data center topics to the policy.
 */

#ifndef JANUS_WM_WRIST_H
#define JANUS_WM_WRIST_H

#include "datacenter/topics/health.h"
#include "power/display.h"

/*
 * How long a turn of the wrist is believed to be on its way without a word from the health
 * service: longer than the second it takes at most, for the sensor may have failed meanwhile.
 */
#define WRIST_TURN_LIMIT_MS 1500U

/* A turn that a raise may follow */
struct wrist_turn {
	bool on;
	uint32_t since_ms;
};

static inline bool wrist_turning(struct wrist_turn *t, bool dark, uint32_t now)
{
	t->on &= dark && now - t->since_ms < WRIST_TURN_LIMIT_MS;
	return t->on;
}

/* The data center executor and the decision run on the GUI thread.
 * A reversal invalidates an unconsumed event from an earlier batch. */
static inline bool wrist_post(struct display_gesture *g, const struct dc_topic *topic,
			      const void *payload)
{
	if (topic == &dc_health_raise) {
		const struct dc_health_raise *raise = payload;

		*g = (struct display_gesture){
			.action = DISPLAY_RAISE,
			.at_ms = raise->at_ms,
			.since_ms = raise->at_ms,
		};
	} else if (topic == &dc_health_lower) {
		const struct dc_health_lower *lower = payload;

		if (lower->cancel) {
			if (g->action == DISPLAY_LOWER && g->at_ms == lower->at_ms)
				g->action = DISPLAY_KEEP;
			return false;
		}
		*g = (struct display_gesture){
			.action = DISPLAY_LOWER,
			.at_ms = lower->at_ms,
			.since_ms = lower->since_ms,
			.put_back = lower->put_back,
		};
	} else {
		return false;
	}
	return true;
}

#endif
