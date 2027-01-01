// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The time of a score, see score.h.
 */
#include "haptics/score.h"

bool score_valid(const struct dc_haptics_score *s, uint32_t most_on_ms)
{
	uint32_t over = 0;

	if (s->count == 0 || s->count > DC_HAPTICS_PULSES || s->rounds == 0 ||
	    s->round_ms < DC_HAPTICS_ROUND_LEAST_MS || s->round_ms > DC_HAPTICS_ROUND_MOST_MS)
		return false;
	for (uint32_t i = 0; i < s->count; i++) {
		uint32_t at = s->pulse[i].at_ms, on = s->pulse[i].on_ms;

		if (on == 0 || on > most_on_ms || at < over)
			return false;
		over = at + on;
	}
	return over <= s->round_ms;
}

bool score_next(const struct dc_haptics_score *s, uint32_t first, uint32_t now,
		struct score_pulse *p)
{
	uint32_t pulses = (uint32_t)s->rounds * s->count;
	/* Below 0 before the start. In 64 bits, as what is taken off it may pass the 32nd */
	int64_t gone = (int32_t)(now - s->start_ms);

	/* Whole rounds of which even the end is too late */
	if (gone > SCORE_LATE_MS) {
		uint32_t past = (uint32_t)(gone - SCORE_LATE_MS) / s->round_ms * s->count;

		if (first < past)
			first = past;
	}
	for (; first < pulses; first++) {
		uint32_t i = first % s->count;
		int64_t wait = (int64_t)(first / s->count) * s->round_ms + s->pulse[i].at_ms - gone;

		if (wait < -SCORE_LATE_MS)
			continue;
		p->number = first;
		p->wait_ms = wait > 0 ? (uint32_t)wait : 0;
		p->on_ms = s->pulse[i].on_ms;
		return true;
	}
	return false;
}
