// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The picture of a heart, see heart_shape.h.
 */
#include "widgets/heart_shape.h"

/* The shape, in parts of half its width */
#define UNIT 4096
static const struct heart_arc lobe = { 1925, 1638, 2171 };
static const struct heart_arc side = { -4060, 3989, 8602 };
static const struct heart_arc tip = { 0, -3031, 492 };
/* How much farther up it goes than down, halved */
#define ABOVE 143

#define LEAST(a, b) ((a) < (b) ? (a) : (b))

static int32_t part_of(int32_t unit, int32_t width)
{
	return (int32_t)((int64_t)unit * width / (2 * UNIT));
}

static struct heart_arc arc_of(const struct heart_arc *a, int32_t width)
{
	return (struct heart_arc){ part_of(a->x, width), part_of(a->y - ABOVE, width),
				   part_of(a->r, width) };
}

/* So many pixels have some of it: one whose middle is less than half a px beyond the edge has */
static int32_t whole_px(int32_t part)
{
	return (part + HEART_PX - 1) / HEART_PX;
}

void heart_shape_size(struct heart_shape *s, int32_t width)
{
	int32_t most = HEART_WIDEST * HEART_PX;

	width = width < HEART_PX ? HEART_PX : width > most ? most : width;
	s->lobe = arc_of(&lobe, width);
	s->side = arc_of(&side, width);
	s->tip = arc_of(&tip, width);
	s->across = whole_px(s->lobe.x + s->lobe.r);
	s->up = whole_px(s->lobe.y + s->lobe.r);
	s->down = whole_px(s->tip.r - s->tip.y);
}

void heart_shape_color(struct heart_shape *s, uint32_t rgb)
{
	for (uint32_t i = 0; i <= HEART_PX; i++) {
		uint32_t red = ((rgb >> 16 & 255) * i * 31 / HEART_PX + 127) / 255;
		uint32_t green = ((rgb >> 8 & 255) * i * 63 / HEART_PX + 127) / 255;
		uint32_t blue = ((rgb & 255) * i * 31 / HEART_PX + 127) / 255;

		s->ink[i] = (uint16_t)(red << 11 | green << 5 | blue);
	}
}

struct heart_box heart_shape_box(const struct heart_shape *s)
{
	return (struct heart_box){ -s->across, -s->up, s->across - 1, s->down - 1 };
}

/* The integer part of a square root by Newton's steps, few from a guess that is near */
static int32_t root_of(uint32_t square, int32_t guess)
{
	uint32_t h = guess > 0 ? (uint32_t)guess : 1U << 15, next;

	if (!square)
		return 0;
	/* From the first step on it is no less than the root and comes down to it */
	h = (h + square / h) / 2;
	while ((next = (h + square / h) / 2) < h)
		h = next;
	return (int32_t)h;
}

/* Above 0 for a point left of the line from the middle of the side's circle to that of an arc */
static int32_t beside(const struct heart_shape *s, const struct heart_arc *a, int32_t x, int32_t y)
{
	return (y - s->side.y) * (a->x - s->side.x) - (x - s->side.x) * (a->y - s->side.y);
}

/* How far a point of the right half is outside the heart, less than 0 inside. from is a guess */
static int32_t outside(const struct heart_shape *s, int32_t x, int32_t y, int32_t *from)
{
	const struct heart_arc *a = beside(s, &s->lobe, x, y) > 0 ? &s->lobe :
				    beside(s, &s->tip, x, y) < 0  ? &s->tip :
								    &s->side;
	int32_t dx = x - a->x, dy = y - a->y;

	*from = root_of((uint32_t)(dx * dx + dy * dy), *from);
	return *from - a->r;
}

static void fill(uint16_t *to, int32_t n, uint16_t color)
{
	while (n-- > 0)
		*to++ = color;
}

/* How much of a pixel the heart has, in the color for it */
static uint16_t ink_of(const struct heart_shape *s, int32_t d)
{
	int32_t ink = HEART_PX / 2 - d;

	return s->ink[ink < 0 ? 0 : ink > HEART_PX ? HEART_PX : ink];
}

/* Pixels that are as black as the first is, from how far that is outside */
static int32_t black(int32_t d)
{
	return d >= HEART_PX / 2 ? (d - HEART_PX / 2) / HEART_PX + 1 : 1;
}

/*
 * The right half of a row, n pixels from the middle on. Seen from either end the heart is no nearer
 * than the circle of the arc, so what is black is passed over at once. What is between the first
 * pixel that is all heart and the last one is heart, too: the two lobes are a half each.
 */
static void half_row(const struct heart_shape *s, uint16_t *to, int32_t n, int32_t y)
{
	int32_t from = s->side.r, run, d, i = 0, end = n;

	while (i < n && (d = outside(s, i * HEART_PX + HEART_PX / 2, y, &from)) > -HEART_PX / 2) {
		run = LEAST(black(d), n - i);
		fill(to + i, run, ink_of(s, d));
		i += run;
	}
	while (i < end &&
	       (d = outside(s, end * HEART_PX - HEART_PX / 2, y, &from)) > -HEART_PX / 2) {
		run = LEAST(black(d), end - i);
		end -= run;
		fill(to + end, run, ink_of(s, d));
	}
	fill(to + i, end - i, s->ink[HEART_PX]);
}

void heart_shape_paint(const struct heart_shape *s, uint16_t *to, unsigned stride,
		       const struct heart_box *box)
{
	uint16_t row[HEART_WIDEST / 2 + 1];
	int32_t n = s->across;

	for (int32_t y = box->y1; y <= box->y2; y++, to += stride) {
		if (y < -s->up || y >= s->down) {
			fill(to, box->x2 - box->x1 + 1, 0);
			continue;
		}
		half_row(s, row, n, -(y * HEART_PX + HEART_PX / 2));
		for (int32_t x = box->x1; x <= box->x2; x++) {
			int32_t i = x < 0 ? -1 - x : x;

			to[x - box->x1] = i < n ? row[i] : 0;
		}
	}
}
