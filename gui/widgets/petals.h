/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The picture of the breathing flower (gui/breath.h): six translucent circles, teal at one side
 * of the ring and green at the other, each pixel worked out once.
 *
 * A circle looks the same however it is turned, so its picture is a table: how much light it lets
 * through at a distance from its center, denser towards the rim, with a soft edge a pixel wide.
 * Light that passes several circles is weakened by each, whatever their order, so the logarithms
 * of the tables add up, one byte a pixel. What the sum takes away of the black behind is the color,
 * which runs across the flower from teal to green. So a pixel under six circles costs six
 * additions of a byte and one look at a table of colors, and the circles' centers and sizes are
 * exact to 1/256 px: they move without a step.
 *
 * No LVGL in here, and no memory of its own.
 */
#ifndef GUI_WIDGETS_PETALS_H
#define GUI_WIDGETS_PETALS_H

#include "gui/breath.h"

#include <stdint.h>

/* Steps of the square of the distance, of the way from teal to green, and of the sum of depths */
#define PETALS_STEPS  1024
#define PETALS_HUES   16
#define PETALS_DEPTHS 256
/* The widest area that can be painted at once, in px */
#define PETALS_WIDEST 512

/* What is the same for every flower, worked out once */
struct petals_ink {
	/* RGB565, in two versions half a step of a channel apart, for the pixels of either color of
	 * a chessboard: the eye sees the shade in between */
	uint16_t color[2][PETALS_HUES][PETALS_DEPTHS];
	/* The square root of i + 1/2, in 1/256 */
	uint16_t root[PETALS_STEPS];
	/* The depth of a circle at so many 64ths of its radius */
	uint8_t profile[65];
};

/* A flower ready to be painted */
struct petals {
	const struct petals_ink *ink;
	struct breath_flower at;
	/* The depth at a distance whose square is so many 1 << shift, in 1/65536 px^2 */
	uint8_t depth[PETALS_STEPS];
	unsigned shift;
	/* How far a circle reaches with its soft edge, and without, and how far its depth changes
	 * so slowly that eight pixels share it, squared, in 1/65536 px^2 */
	uint32_t outer, inner, flat;
	/* The hue in the middle of the ring, and how it changes from a px to the next, each in
	 * 1/65536 of a step */
	int32_t hue, hue_x, hue_y;
};

/* The rows and columns of a flower that are not black, in px from the middle, both ends in */
struct petals_box {
	int32_t x1, y1, x2, y2;
};

void petals_mix(struct petals_ink *ink);
void petals_set(struct petals *p, const struct petals_ink *ink, const struct breath_flower *at);
struct petals_box petals_box(const struct breath_flower *at);
/*
 * Write the pixels of a box, whose rows are at most PETALS_WIDEST px wide: black, and the flower on
 * it. The pixel at 0, 0 is the one right of and below the middle.
 */
void petals_paint(const struct petals *p, uint16_t *to, unsigned stride,
		  const struct petals_box *box);

#endif /* GUI_WIDGETS_PETALS_H */
