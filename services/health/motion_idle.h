/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Detect sustained stillness before arming the accelerometer interrupt.
 */
#ifndef JANUS_MOTION_IDLE_H
#define JANUS_MOTION_IDLE_H

#include "health/motion_hw.h"

struct motion_idle {
	struct motion_sample anchor;
	int32_t x, y, z;
	unsigned used, quiet;
};

static inline bool pose_changed(const struct motion_sample *a, const struct motion_sample *b)
{
	int dx = a->x - b->x, dy = a->y - b->y, dz = a->z - b->z;

	return dx < -40 || dx > 40 || dy < -40 || dy > 40 || dz < -40 || dz > 40;
}

static inline bool motion_quiet(struct motion_idle *s, const struct motion_sample *v,
				unsigned count, bool gap)
{
	if (gap)
		*s = (struct motion_idle){ 0 };
	for (unsigned i = 0; i < count; i++) {
		struct motion_sample mean;

		/* Reject single-frame vibration without averaging over a step. */
		s->x += v[i].x;
		s->y += v[i].y;
		s->z += v[i].z;
		if (++s->used < 4)
			continue;
		mean = (struct motion_sample){ s->x / 4, s->y / 4, s->z / 4 };
		s->used = 0;
		s->x = s->y = s->z = 0;
		/* Compare to a fixed pose so a gradual turn keeps the stream alive. */
		if (!s->quiet || pose_changed(&mean, &s->anchor)) {
			s->anchor = mean;
			s->quiet = 0;
		}
		s->quiet += 4;
	}
	/* A ten-frame watermark with an odd initial offset can miss every
	 * four-frame boundary forever. Check the tail before parking. */
	if (s->quiet < 4000 / MOTION_SAMPLE_MS)
		return false;
	if (s->used) {
		int n = s->used;
		struct motion_sample tail = { s->x / n, s->y / n, s->z / n };

		return !pose_changed(&tail, &s->anchor);
	}
	return true;
}

#endif
