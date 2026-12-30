// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Convert 50 Hz XYZ batches into Bangle.js steps, and count those that belong to a walk.
 */
#include "health/steps.h"

/* A boxcar average before decimation preserves the phase across FIFO boundaries. */
static uint32_t power_of_mean(int32_t sum)
{
	int32_t counts = (int64_t)sum * 8192 / 4000;

	return (uint32_t)((int64_t)counts * counts);
}

unsigned steps_feed(struct step_stream *s, const struct motion_sample *samples, unsigned count,
		    bool gap)
{
	uint32_t before = s->total;

	if (gap) {
		stepcount_init(&s->state);
		s->walk = (struct walk){ 0 };
		s->used = 0;
		s->sum[0] = s->sum[1] = s->sum[2] = 0;
	}
	for (unsigned i = 0; i < count; i++) {
		uint32_t squared = 0;

		s->sum[0] += samples[i].x;
		s->sum[1] += samples[i].y;
		s->sum[2] += samples[i].z;
		if (++s->used < 4)
			continue;
		for (int j = 0; j < 3; j++) {
			squared += power_of_mean(s->sum[j]);
			s->sum[j] = 0;
		}
		s->used = 0;
		s->total +=
			walk_feed(&s->walk, squared, (unsigned)stepcount_new(&s->state, squared));
	}
	return s->total - before;
}
