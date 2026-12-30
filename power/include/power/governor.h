/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Load tracking across a descending list of operating points.
 */

/**
 * @file
 * @brief Choose the next CPU operating point from demand and interaction.
 */
#ifndef JANUS_POWER_GOVERNOR_H
#define JANUS_POWER_GOVERNOR_H

#include <stdint.h>
#include <stdbool.h>

/** Thresholds in per mille, consecutive low samples and boost time in ms. */
struct power_load_limits {
	uint16_t high;
	uint16_t low;
	uint16_t samples;
	uint16_t hold_ms;
};

/** Single owner. State starts zeroed. Times use a wrapping 32-bit ms clock. */
struct power_governor {
	uint32_t last_input;
	uint16_t quiet;
	bool boosted;
};

/**
 * @brief Begin or extend an interactive request. Request the first point now.
 * @param state Governor state for this CPU.
 * @param now Current millisecond timestamp.
 */
static inline void power_boost(struct power_governor *state, uint32_t now)
{
	state->last_input = now;
	state->boosted = true;
	state->quiet = 0;
}

/**
 * @brief Step once per complete load window. A boost or constraint wins immediately.
 * @param state Governor state, reset when sampling stops.
 * @param limits Strict thresholds (low < high), at least one quiet window.
 * @param current Active index from zero (fastest) through last.
 * @param last Index of the slowest enabled point.
 * @param now Milliseconds. Sample at least once per 32-bit counter wrap.
 * @param load Active time in per mille. Unknown or invalid readings require full speed.
 * @param urgent An independent latency request needs full speed.
 * @return Next index. The caller retains the actual index on refusal.
 */
static inline unsigned power_next_rate(struct power_governor *state,
				       const struct power_load_limits *limits, unsigned current,
				       unsigned last, uint32_t now, int load, bool urgent)
{
	if (state->boosted && now - state->last_input >= limits->hold_ms)
		state->boosted = false;
	if (urgent || state->boosted || load < 0 || load > 1000) {
		state->quiet = 0;
		return 0;
	}
	if (load >= limits->low || current == last) {
		state->quiet = 0;
		return load > limits->high && current ? current - 1 : current;
	}
	if (++state->quiet < limits->samples)
		return current;
	state->quiet = 0;
	return current + 1;
}

#endif
