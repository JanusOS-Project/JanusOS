// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The time of a heart that beats, see gui/heartbeat.h.
 */
#include "gui/heartbeat.h"

#define MINUTE_MS 60000U

/* From 0 to HEARTBEAT_ONE with part of whole, at rest at both ends: 3t^2 - 2t^3 */
static int32_t ease(uint32_t part, uint32_t whole)
{
	uint64_t t = (uint64_t)part * HEARTBEAT_ONE / whole;

	return (int32_t)(t * t / HEARTBEAT_ONE * (3 * HEARTBEAT_ONE - 2 * t) / HEARTBEAT_ONE);
}

/* How much of beats has passed since the rate was set, the beat it was in from its beginning */
static uint64_t gone(const struct heartbeat *h, uint32_t now)
{
	return h->phase + (uint64_t)(now - h->since) * h->rate * HEARTBEAT_ONE / MINUTE_MS;
}

void heartbeat_set(struct heartbeat *h, uint32_t now, uint16_t rate)
{
	struct heartbeat_now at = heartbeat_at(h, now);

	h->since = now;
	h->phase = at.phase;
	/* Nothing of the beat is left to be seen */
	h->last = !rate && at.beats_on && at.phase < HEARTBEAT_REST;
	if (!at.beats_on)
		h->phase = 0;
	if (rate)
		h->rate = rate;
	else if (!h->last)
		h->rate = 0;
}

struct heartbeat_now heartbeat_at(const struct heartbeat *h, uint32_t now)
{
	uint64_t all = gone(h, now);
	struct heartbeat_now at = {
		.phase = (uint32_t)(all % HEARTBEAT_ONE),
		.beats = (uint32_t)(all / HEARTBEAT_ONE),
		.beats_on = h->rate && !(h->last && all >= HEARTBEAT_REST),
	};

	if (!at.beats_on) {
		at.phase = at.beats = 0;
		return at;
	}
	if (at.phase < HEARTBEAT_FULL)
		at.swell = ease(at.phase, HEARTBEAT_FULL);
	else if (at.phase < HEARTBEAT_REST)
		at.swell = HEARTBEAT_ONE -
			   ease(at.phase - HEARTBEAT_FULL, HEARTBEAT_REST - HEARTBEAT_FULL);
	else
		at.rest_ms = (uint32_t)(((uint64_t)(HEARTBEAT_ONE - at.phase) * MINUTE_MS +
					 (uint64_t)h->rate * HEARTBEAT_ONE - 1) /
					((uint64_t)h->rate * HEARTBEAT_ONE));
	return at;
}
