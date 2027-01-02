/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The picture of a heart of any size, with a soft edge, exact to a part of a pixel: it grows
 * without a step.
 *
 * Each half of it is bounded by three arcs that go over into each other: a lobe, a side with a
 * large radius, and the tip. How far a pixel is from the edge is how far it is from the circle of
 * its arc. So a row takes a few looks, at the pixels of its edges.
 *
 * No LVGL in here, and no memory of its own.
 */
#ifndef GUI_WIDGETS_HEART_SHAPE_H
#define GUI_WIDGETS_HEART_SHAPE_H

#include <stdbool.h>
#include <stdint.h>

/* A pixel, in the shape's own unit */
#define HEART_PX 64
/* The widest there is, in px */
#define HEART_WIDEST 256

/* A circle: its middle, up and to the right of the heart's, and its radius */
struct heart_arc {
	int32_t x, y, r;
};

struct heart_shape {
	/* Of the right half, in 1/HEART_PX px */
	struct heart_arc lobe, side, tip;
	/* RGB565 by how many 1/HEART_PX of a pixel the heart has of it */
	uint16_t ink[HEART_PX + 1];
	/* The pixels it reaches from the middle, to either side, up and down */
	int32_t across, up, down;
};

/* Pixels from the middle of a heart, both ends in. 0, 0 is the one right of and below it */
struct heart_box {
	int32_t x1, y1, x2, y2;
};

/* A heart so wide, in 1/HEART_PX px. It is lower than it is wide, and its box is in the middle */
void heart_shape_size(struct heart_shape *s, int32_t width);
/* Its color, 0xrrggbb, on black */
void heart_shape_color(struct heart_shape *s, uint32_t rgb);
/* The pixels that are not black */
struct heart_box heart_shape_box(const struct heart_shape *s);
/* Write the pixels of a box: black, and the heart on it */
void heart_shape_paint(const struct heart_shape *s, uint16_t *to, unsigned stride,
		       const struct heart_box *box);

#endif /* GUI_WIDGETS_HEART_SHAPE_H */
