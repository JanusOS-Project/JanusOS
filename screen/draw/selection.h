/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Cost and image fidelity gates. No LVGL state or device access.
 */
#ifndef JANUS_DRAW_SELECTION_H
#define JANUS_DRAW_SELECTION_H

#include "janus/drivers/blit.h"
#include <zephyr/sys/util.h>
#include <stdlib.h>

static inline bool transformed(const struct blit_job *j)
{
	return j->src && (j->angle || j->scale_x != 256 || j->scale_y != 256);
}

static inline bool opaque(const struct blit_job *j)
{
	return j->alpha == 255 && j->format == BLIT_FMT_RGB565 && !transformed(j);
}

/* With arbitrary angles, bilinear edge coverage differs from LVGL.
 * Keep the full inverse-mapped clip inside the source's inscribed disc. */
static inline bool interior(const struct blit_job *j)
{
	int r = MIN(MIN(j->pivot_x, j->src_w - 1 - j->pivot_x),
		    MIN(j->pivot_y, j->src_h - 1 - j->pivot_y)) -
		2;
	int x = j->x + j->pivot_x, y = j->y + j->pivot_y;
	int dx = MAX(abs(x), abs(j->w - 1 - x));
	int dy = MAX(abs(y), abs(j->h - 1 - y));
	r = r * j->scale_x / 256;
	return r > 0 && dx * dx + dy * dy <= r * r;
}

/* Match end-to-end timings, including the cost of copying a private band.
 * Only a write confined to complete, owned cache lines can skip staging. */
static inline bool worthwhile(const struct blit_job *j, unsigned pitch, bool direct)
{
	unsigned pixels = j->w * j->h;

	if (opaque(j))
		return direct && j->w == pitch && pixels >= (j->src ? 9216u : 4096u);
	if (!j->src)
		return false;
	if (j->angle) {
		if (j->src_stride > 224 || !(j->angle % 1800))
			return false;
		if (j->angle % 900)
			return pixels >= 2048 && interior(j);
		return pixels >= 9216;
	}
	if (transformed(j))
		return pixels >= 256 && j->w * 12u >= pitch;
	return pixels >= 1024 && j->w * 8u >= pitch;
}

#endif /* JANUS_DRAW_SELECTION_H */
