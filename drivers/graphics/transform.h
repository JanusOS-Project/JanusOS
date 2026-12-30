/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Map a device-independent job to the two EPIC sampling axes.
 */
#ifndef JANUS_EPIC_TRANSFORM_H
#define JANUS_EPIC_TRANSFORM_H

#include "geometry.h"

struct epic_axis {
	uint32_t step;
	uint32_t phase;
	uint16_t first;
	uint16_t last;
	uint16_t extent;
	uint16_t origin;
	uint16_t pivot;
};

struct epic_window {
	struct epic_axis x, y;
	uint16_t degrees;
	uint16_t sine, cosine;
	bool visible;
};

int epic_window_prepare(const struct blit_job *j, const struct blit_clip *clip,
			struct epic_window *window);

#endif /* JANUS_EPIC_TRANSFORM_H */
