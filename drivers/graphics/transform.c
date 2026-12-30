// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * EPIC rotates the source in a positive coordinate space, then samples
 * that plane at inverse 16.16 increments. Clip in destination space and
 * advance the phase instead of moving pointers outside the source.
 */
#include "transform.h"

#include <limits.h>
#include <stdlib.h>

#define ONE	  65536
#define MAX_PLANE 2047

/* round(32767 * sin(degrees * pi / 180)) for one quadrant. */
static const uint16_t quadrant[] = {
	0,     572,   1144,  1715,  2286,  2856,  3425,	 3993,	4560,  5126,  5690,  6252,  6813,
	7371,  7927,  8481,  9032,  9580,  10126, 10668, 11207, 11743, 12275, 12803, 13328, 13848,
	14364, 14876, 15383, 15886, 16383, 16876, 17364, 17846, 18323, 18794, 19260, 19720, 20173,
	20621, 21062, 21497, 21925, 22347, 22762, 23170, 23571, 23964, 24351, 24730, 25101, 25465,
	25821, 26169, 26509, 26841, 27165, 27481, 27788, 28087, 28377, 28659, 28932, 29196, 29451,
	29697, 29934, 30162, 30381, 30591, 30791, 30982, 31163, 31335, 31498, 31650, 31794, 31927,
	32051, 32165, 32269, 32364, 32448, 32523, 32587, 32642, 32687, 32722, 32747, 32762, 32767,
};

static int sine(int angle)
{
	int pos = angle % 1800;
	int part, whole, value;

	if (pos > 900)
		pos = 1800 - pos;
	whole = pos / 10;
	part = pos % 10;
	value = quadrant[whole];
	if (part)
		value += (quadrant[whole + 1] - value) * part / 10;
	return angle % 3600 < 1800 ? value : -value;
}

/* The source origin, pivot and rotated corners must fit the same
 * unsigned 11-bit rectangle. Allow one filter sample around each edge. */
static int plane(struct epic_axis *a, int length, int pivot, int low, int high)
{
	int shift = MAX(0, -MIN(pivot, low - 1));
	int end = shift + MAX(high + 1, length - 1);

	if (end > MAX_PLANE || pivot + shift > MAX_PLANE)
		return -ENOTSUP;
	a->origin = shift;
	a->pivot = shift + pivot;
	a->extent = end;
	return 0;
}

static int rotate(struct epic_window *win, const struct blit_job *j, int angle, int width,
		  int height)
{
	int s = sine(angle), c = sine(angle + 900);
	int left = INT_MAX, top = INT_MAX, right = INT_MIN, bottom = INT_MIN;
	int rc;

	for (unsigned n = 0; n < 4; n++) {
		int x = (n & 1 ? width : 0) - j->pivot_x;
		int y = (n & 2 ? height : 0) - j->pivot_y;
		int rx = j->pivot_x + ((x * c - y * s) >> 15);
		int ry = j->pivot_y + ((x * s + y * c) >> 15);

		left = MIN(left, rx);
		right = MAX(right, rx);
		top = MIN(top, ry);
		bottom = MAX(bottom, ry);
	}
	/* The quadrant decoder bypasses forced coefficients at a multiple
	 * of 90 degrees. Select the interior of that quadrant instead. */
	win->degrees = angle / 10;
	if (win->degrees % 90 == 0)
		win->degrees++;
	win->sine = abs(s) >> 3;
	win->cosine = abs(c) >> 3;
	rc = plane(&win->x, width, j->pivot_x, left, right);
	return rc ? rc : plane(&win->y, height, j->pivot_y, top, bottom);
}

static bool sample_axis(struct epic_axis *a, int offset, int pivot, unsigned scale, int start,
			int count)
{
	int sample, first, extent;
	int64_t initial;

	/* (dst - offset - pivot) / scale + pivot + plane translation.
	 * The geometry check bounds coordinates to 10 signed-magnitude
	 * bits. Use wide arithmetic for the inverse at minimum scale. */
	a->step = scale ? DIV_ROUND_CLOSEST(256U * ONE, scale) : ONE;
	initial = (int64_t)(start - offset - pivot) * a->step + (int64_t)(pivot + a->origin) * ONE;

	first = initial < 0 ? (int)DIV_ROUND_UP(-initial, a->step) : 0;
	if (first >= count)
		return false;
	initial += (int64_t)first * a->step;
	extent = (int)a->extent * ONE;
	if (initial > extent)
		return false;
	sample = (int)initial;
	a->first = first;
	a->last = MIN(count - 1, first + (extent - sample) / (int)a->step);
	a->phase = sample;
	return true;
}

int epic_window_prepare(const struct blit_job *j, const struct blit_clip *clip,
			struct epic_window *window)
{
	int w = j->src_w ? j->src_w : j->w;
	int h = j->src_h ? j->src_h : j->h;
	int angle = (j->angle % 3600 + 3600) % 3600;
	int rc;

	*window = (struct epic_window){ 0 };
	if (!j->src || !j->alpha)
		return 0;
	window->x.extent = w - 1;
	window->y.extent = h - 1;
	if (angle) {
		rc = rotate(window, j, angle, w, h);
		if (rc)
			return rc;
	}
	window->visible = sample_axis(&window->x, j->x, j->pivot_x, j->scale_x, clip->x, clip->w) &&
			  sample_axis(&window->y, j->y, j->pivot_y, j->scale_y, clip->y, clip->h);
	if (window->x.phase >= BIT(26) || window->y.phase >= BIT(26))
		return -ENOTSUP;
	return 0;
}
