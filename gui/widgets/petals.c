// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The picture of the breathing flower, see petals.h.
 */
#include "widgets/petals.h"

#include <string.h>

/* A depth of 1 lets exp(-1/68) of the light through: six circles at their densest stay below 256 */
#define DEPTH	  68
#define DEPTH_Q32 4232268165ULL
/* What a circle takes of the light, in 1/65536: in the middle, at three quarters, at the rim */
#define ALPHA_MIDDLE 20316
#define ALPHA_LATE   23593
#define ALPHA_RIM    30147

static const uint8_t teal[3] = { 38, 178, 206 }, green[3] = { 126, 230, 150 };

/* The integer part of a square root by Newton's steps, few from a guess that is near */
static uint32_t root_of(uint32_t square, uint32_t guess)
{
	uint32_t h = guess ? guess : 1U << 15, next;

	if (!square)
		return 0;
	/* From the first step on it is no less than the root and comes down to it */
	h = (h + square / h) / 2;
	while ((next = (h + square / h) / 2) < h)
		h = next;
	return h;
}

/* -ln(1 - alpha) * DEPTH, rounded, by its series: alpha is less than a half */
static uint8_t depth_of(uint32_t alpha)
{
	uint64_t power = (uint64_t)alpha << 8, sum = 0;

	for (unsigned n = 1; n <= 12; n++) {
		sum += power / n;
		power = power * alpha >> 16;
	}
	return (uint8_t)((sum * DEPTH + (1U << 23)) >> 24);
}

void petals_mix(struct petals_ink *ink)
{
	uint64_t through = 1ULL << 24;

	for (uint32_t i = 0; i < PETALS_STEPS; i++)
		ink->root[i] = (uint16_t)root_of((2 * i + 1) << 15, 0);
	for (uint32_t i = 0; i <= 64; i++)
		ink->profile[i] =
			depth_of(i < 48 ? ALPHA_MIDDLE + (ALPHA_LATE - ALPHA_MIDDLE) * i / 48 :
					  ALPHA_LATE + (ALPHA_RIM - ALPHA_LATE) * (i - 48) / 16);
	for (unsigned d = 0; d < PETALS_DEPTHS; d++) {
		uint32_t light = (1U << 24) - (uint32_t)through;

		for (int h = 0; h < PETALS_HUES; h++) {
			/* Quarters of a step of each channel: the pixels of a chessboard round at
			 * one and at three of them */
			uint32_t quarters[3];

			for (unsigned c = 0; c < 3; c++) {
				uint32_t most = c == 1 ? 63 : 31;
				uint32_t full =
					(uint32_t)(teal[c] * (PETALS_HUES - 1 - h) + green[c] * h);

				quarters[c] = (uint32_t)(((uint64_t)light * full * most * 4) /
								 (255 * (PETALS_HUES - 1)) >>
							 24);
			}
			for (unsigned v = 0; v < 2; v++) {
				uint32_t up = 1 + 2 * v;

				ink->color[v][h][d] = (uint16_t)((quarters[0] + up) / 4 << 11 |
								 (quarters[1] + up) / 4 << 5 |
								 (quarters[2] + up) / 4);
			}
		}
		through = through * DEPTH_Q32 >> 32;
	}
}

void petals_set(struct petals *p, const struct petals_ink *ink, const struct breath_flower *at)
{
	int32_t outer = at->radius + 128, inner = at->radius > 128 ? at->radius - 128 : 0;
	int32_t flat = at->radius * 3 / 4;
	int64_t across;

	p->ink = ink;
	p->at = *at;
	p->outer = (uint32_t)(outer * outer);
	p->inner = (uint32_t)(inner * inner);
	p->flat = (uint32_t)(flat * flat);
	p->shift = 8;
	while (p->outer >> p->shift >= PETALS_STEPS)
		p->shift += 2;
	for (uint32_t i = 0; i <= p->outer >> p->shift; i++) {
		int32_t away = (int32_t)((uint32_t)ink->root[i] << (p->shift / 2) >> 8);
		int32_t depth = ink->profile[away < at->radius ? away * 64 / at->radius : 64];

		if (away > inner)
			depth = away < outer ? (depth * (outer - away) + 128) >> 8 : 0;
		p->depth[i] = (uint8_t)depth;
	}
	/* Half way in the middle, and 1.3 * away / reach^2 of the whole way less for each px
	 * towards the first circle: what comes nearest to six circles that each have one color,
	 * from teal for the first to green for the one across from it */
	across = at->reach ? (int64_t)(at->reach - at->radius) * 256 * (PETALS_HUES - 1) * 85197 /
				     ((int64_t)at->reach * at->reach) :
			     0;
	p->hue_x = -(int32_t)(across * at->axis_x >> 16);
	p->hue_y = -(int32_t)(across * at->axis_y >> 16);
	/* Rounded to the nearest step */
	p->hue = (PETALS_HUES - 1) * 34079 + 32768 - (int32_t)((int64_t)p->hue_y * at->y >> 8);
}

/* The px whose middle is at or after so many 1/256 px, and at or before */
static int32_t px_from(int32_t at)
{
	return (at + 127) >> 8;
}

static int32_t px_to(int32_t at)
{
	return (at - 128) >> 8;
}

struct petals_box petals_box(const struct breath_flower *at)
{
	struct petals_box box = { INT32_MAX, INT32_MAX, INT32_MIN, INT32_MIN };
	int32_t outer = at->radius + 128;

	for (unsigned i = 0; i < BREATH_PETALS; i++) {
		int32_t x1 = px_from(at->petal[i].x - outer), x2 = px_to(at->petal[i].x + outer);
		int32_t y1 = px_from(at->petal[i].y - outer), y2 = px_to(at->petal[i].y + outer);

		box.x1 = x1 < box.x1 ? x1 : box.x1;
		box.y1 = y1 < box.y1 ? y1 : box.y1;
		box.x2 = x2 > box.x2 ? x2 : box.x2;
		box.y2 = y2 > box.y2 ? y2 : box.y2;
	}
	return box;
}

/* Add a circle's depth to n pixels one by one, the first with its middle x from the center */
static void add_edge(const struct petals *p, uint8_t *sum, int32_t n, int32_t x, uint32_t up)
{
	uint32_t square = (uint32_t)(x * x) + up, step = (uint32_t)(512 * x + 65536);

	for (; n > 0; n--) {
		*sum++ += p->depth[square >> p->shift];
		square += step;
		step += 131072;
	}
}

/*
 * The same inside the circle, where the depth changes so slowly that two pixels share it: n words
 * of four pixels. No sum passes a byte, so no byte carries into its neighbour.
 */
static void add_words(const struct petals *p, uint32_t *sum, int32_t n, int32_t x, uint32_t up)
{
	uint32_t square, step;
	unsigned shift = p->shift;

	/* Between the two */
	x += 128;
	square = (uint32_t)(x * x) + up;
	step = (uint32_t)(1024 * x + 262144);
	for (; n > 0; n--) {
		uint32_t two = p->depth[square >> shift];

		square += step;
		step += 524288;
		two |= (uint32_t)p->depth[square >> shift] << 16;
		square += step;
		step += 524288;
		*sum++ += two | two << 8;
	}
}

/* The same nearer to the center, where eight pixels share it: n times two words */
static void add_pairs(const struct petals *p, uint32_t *sum, int32_t n, int32_t x, uint32_t up)
{
	uint32_t square, step;
	unsigned shift = p->shift;

	/* Between the fourth and the fifth */
	x += 896;
	square = (uint32_t)(x * x) + up;
	step = (uint32_t)(4096 * x + 4194304);
	for (; n > 0; n--, sum += 2) {
		uint32_t all = p->depth[square >> shift] * 0x01010101U;

		square += step;
		step += 8388608;
		sum[0] += all;
		sum[1] += all;
	}
}

/* The C library's memset() is written to be small, a byte at a time */
static void clear(uint32_t *to, int32_t n)
{
	for (; n >= 4; n -= 4, to += 4)
		to[0] = to[1] = to[2] = to[3] = 0;
	while (n-- > 0)
		*to++ = 0;
}

/* Black pixels, which may begin in the middle of a word */
static void blacken(uint16_t *to, int32_t n)
{
	const uint32_t two = 0;

	if (n > 0 && ((uintptr_t)to & 2U)) {
		*to++ = 0;
		n--;
	}
	/* A constant size permits word stores without aliasing the row */
	for (; n >= 8; n -= 8, to += 8) {
		memcpy(to, &two, sizeof(two));
		memcpy(to + 2, &two, sizeof(two));
		memcpy(to + 4, &two, sizeof(two));
		memcpy(to + 6, &two, sizeof(two));
	}
	while (n-- > 0)
		*to++ = 0;
}

/* The pixels of a row that are worked on: from first on, whole blocks of eight, and those of them
 * that some circle has */
struct span {
	int32_t first, width, lo, hi;
};

/* Pixels of a row from one on up to another one, counted from the first of the span */
struct part {
	int32_t from, to;
};

/* Those within a distance of the center, half being half the width of the circle there: only whole
 * groups of so many, a power of two, and no others than of around */
static struct part within(const struct span *row, int32_t center, uint32_t half, int32_t group,
			  const struct part *around)
{
	struct part w = {
		(px_from(center - (int32_t)half) - row->first + group - 1) & -group,
		(px_to(center + (int32_t)half) - row->first + 1) & -group,
	};

	w.from = w.from > around->from ? w.from : (around->from + group - 1) & -group;
	w.to = w.to < around->to ? w.to : around->to & -group;
	if (w.from >= w.to)
		w.from = w.to = around->to;
	return w;
}

/* Add what a circle has of the row whose middle is up from its center, squared. The groups of
 * pixels are the same wherever a row is cut, as the span is of whole blocks from the middle of the
 * flower on. half keeps the last row's widths */
static void add_circle(const struct petals *p, uint32_t *sums, struct span *row, int32_t center,
		       uint32_t up, uint32_t half[3])
{
	const struct part span = { 0, row->width };
	uint8_t *sum = (uint8_t *)sums;
	struct part all, soft, flat;

	half[0] = root_of(p->outer - up, half[0]);
	all = within(row, center, half[0], 1, &span);
	if (all.from == all.to)
		return;
	row->lo = all.from < row->lo ? all.from : row->lo;
	row->hi = all.to > row->hi ? all.to : row->hi;
	soft = flat = (struct part){ all.to, all.to };
	if (up < p->inner) {
		half[1] = root_of(p->inner - up, half[1]);
		soft = within(row, center, half[1], 4, &all);
		flat = (struct part){ soft.to, soft.to };
	}
	if (up < p->flat) {
		half[2] = root_of(p->flat - up, half[2]);
		flat = within(row, center, half[2], 8, &soft);
	}
	/* Where the first pixel of the span has its middle, from the center */
	center = row->first * 256 + 128 - center;
	add_edge(p, sum + all.from, soft.from - all.from, center + all.from * 256, up);
	add_words(p, sums + soft.from / 4, (flat.from - soft.from) / 4, center + soft.from * 256,
		  up);
	add_pairs(p, sums + flat.from / 4, (flat.to - flat.from) / 8, center + flat.from * 256, up);
	add_words(p, sums + flat.to / 4, (soft.to - flat.to) / 4, center + flat.to * 256, up);
	add_edge(p, sum + soft.to, all.to - soft.to, center + soft.to * 256, up);
}

/* Color the pixels x1 to x2 of a row by their sums, a block of one hue at a time. From one hue to
 * the next is a step that shows, and shows as a column: each of four rows takes it elsewhere */
static void color_row(const struct petals *p, uint16_t *to, const uint32_t *sums,
		      const struct span *row, int32_t x1, int32_t x2, int32_t y)
{
	static const int32_t sooner[4] = { -24576, 8192, -8192, 24576 };
	int32_t at = row->lo & ~7, before = x1 - row->first;
	int32_t end = row->hi < x2 - row->first + 1 ? row->hi : x2 - row->first + 1;
	int32_t hue = p->hue + p->hue_x * (row->first + at + 4) + p->hue_y * y + sooner[y & 3];

	for (; at < end; at += 8, hue += 8 * p->hue_x) {
		int32_t h = hue >> 16;
		const uint16_t *even, *odd;
		uint16_t *out;

		h = h < 0 ? 0 : h < PETALS_HUES ? h : PETALS_HUES - 1;
		even = p->ink->color[y & 1][h];
		odd = p->ink->color[~y & 1][h];
		if (at < before || at + 8 > end) {
			const uint8_t *sum = (const uint8_t *)sums;

			for (int32_t i = at < before ? before : at; i < at + 8 && i < end; i++)
				to[i - before] = (i & 1 ? odd : even)[sum[i]];
			continue;
		}
		out = to + (at - before);
		/* Four pixels with one load of their sums */
		for (const uint32_t *four = sums + at / 4; four < sums + at / 4 + 2; four++) {
			*out++ = even[*four & 0xff];
			*out++ = odd[*four >> 8 & 0xff];
			*out++ = even[*four >> 16 & 0xff];
			*out++ = odd[*four >> 24];
		}
	}
}

void petals_paint(const struct petals *p, uint16_t *to, unsigned stride,
		  const struct petals_box *box)
{
	uint32_t sums[PETALS_WIDEST / 4 + 4], half[BREATH_PETALS][3] = { 0 };
	struct span row = { .first = box->x1 & ~7 };
	int32_t width = box->x2 - box->x1 + 1, before = box->x1 - row.first;
	int32_t reach = p->at.radius + 128;

	row.width = (box->x2 | 7) - row.first + 1;
	for (int32_t y = box->y1; y <= box->y2; y++, to += stride) {
		int32_t lo, hi;

		row.lo = row.width;
		row.hi = 0;
		clear(sums, row.width / 4);
		for (unsigned i = 0; i < BREATH_PETALS; i++) {
			int32_t up = y * 256 + 128 - p->at.petal[i].y;

			if (up > -reach && up < reach)
				add_circle(p, sums, &row, p->at.petal[i].x, (uint32_t)(up * up),
					   half[i]);
		}
		/* Black up to the first block with something in it, and after the last pixel */
		lo = (row.lo & ~7) - before;
		hi = row.hi - before;
		lo = lo < 0 ? 0 : lo < width ? lo : width;
		hi = hi < lo ? lo : hi < width ? hi : width;
		blacken(to, lo);
		color_row(p, to, sums, &row, box->x1, box->x2, y);
		blacken(to + hi, width - hi);
	}
}
