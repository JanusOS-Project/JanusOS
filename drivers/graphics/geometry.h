/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Address and geometry constraints of the SF32LB composition engine.
 */
#ifndef JANUS_EPIC_GEOMETRY_H
#define JANUS_EPIC_GEOMETRY_H

#include "janus/drivers/blit.h"

#include <zephyr/sys/util.h>
#include <errno.h>

#define EPIC_LINE 32U

static inline unsigned pixel_size(enum blit_format fmt)
{
	switch (fmt) {
	case BLIT_FMT_RGB565:
		return 2;
	case BLIT_FMT_ARGB8888:
		return 4;
	case BLIT_FMT_A8:
		return 1;
	default:
		return 0;
	}
}

static inline size_t span(unsigned w, unsigned h, unsigned pitch, unsigned bpp)
{
	return ((h - 1U) * pitch + w) * bpp;
}

static inline bool surface_ok(const void *p, unsigned w, unsigned h, unsigned stride, unsigned bpp)
{
	return p && bpp && w && h && w <= 1024 && h <= 1024 && stride >= w && stride * bpp < 8192 &&
	       IS_ALIGNED(p, bpp) &&
	       (uintptr_t)p <= UINTPTR_MAX - span(w, h, stride, bpp) - EPIC_LINE;
}

static inline bool scale_ok(unsigned scale)
{
	return !scale || (scale >= 25 && scale <= 1024);
}

static inline bool overlap(const void *a, size_t na, const void *b, size_t nb)
{
	return (uintptr_t)a < (uintptr_t)b + nb && (uintptr_t)b < (uintptr_t)a + na;
}

static inline int epic_validate(const struct blit_job *j)
{
	unsigned w, h, bpp;
	size_t size;

	if (!j || !surface_ok(j->dst, j->w, j->h, j->stride, 2))
		return -EINVAL;
	if ((j->clip.w || j->clip.h || j->clip.x || j->clip.y) &&
	    (!j->clip.w || !j->clip.h || j->clip.x + j->clip.w > j->w ||
	     j->clip.y + j->clip.h > j->h))
		return -EINVAL;
	if (!j->src)
		return j->bg || j->mask || j->angle || j->x || j->y || j->scale_x || j->scale_y ||
				       j->format || j->plain ?
			       -EINVAL :
			       0;
	/* One color, and one background. Nobody needs a mask over a plain one */
	if (j->plain && (j->bg || j->mask || j->format == BLIT_FMT_A8))
		return -EINVAL;
	bpp = pixel_size(j->format);
	w = j->src_w ? j->src_w : j->w;
	h = j->src_h ? j->src_h : j->h;
	size = span(j->w, j->h, j->stride, 2);
	if (!surface_ok(j->src, w, h, j->src_stride, bpp) ||
	    overlap(j->dst, size, j->src, span(w, h, j->src_stride, bpp)) ||
	    !scale_ok(j->scale_x) || !scale_ok(j->scale_y) || j->pivot_x < -1023 ||
	    j->pivot_y < -1023 || j->pivot_x > 1023 || j->pivot_y > 1023 || j->x < -1023 ||
	    j->y < -1023 || j->x > 1023 || j->y > 1023)
		return -EINVAL;
	if (j->bg && (!surface_ok(j->bg, j->w, j->h, j->bg_stride, 2) ||
		      overlap(j->dst, size, j->bg, span(j->w, j->h, j->bg_stride, 2))))
		return -EINVAL;
	if (j->mask && (!surface_ok(j->mask, j->w, j->h, j->mask_stride, 1) ||
			overlap(j->dst, size, j->mask, span(j->w, j->h, j->mask_stride, 1))))
		return -EINVAL;
	return 0;
}

#endif /* JANUS_EPIC_GEOMETRY_H */
