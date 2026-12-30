// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Scaling RGB565 pictures by area: each pixel of the result covers the part of the source from
 * x * sw / w to (x + 1) * sw / w across and the same down, and is the average of what is there,
 * each pixel of the source counted for as much of it as is covered (weights()). Down a side and
 * then along it: each row of the result is first a row of sums of the source's rows it covers,
 * and then each of its pixels the sum of the columns of that row it covers.
 *
 * The weights are sixteenths: the edges of the parts fall on sixteenths of a pixel of the
 * source, which is closer than shows. Where they fell on whole pixels, as they did, a picture
 * shrunk by less than half, as the zoom does from the screen to the face picker's card, had most
 * of its pixels the one pixel of the source they fell on, the next one now and then two, and
 * slanted edges stepped and broke up, unevenly, from one size to the next.
 *
 * The zoom does it every frame for the whole screen, so all three colours of a pixel are summed
 * in one word (spread()).
 */
#include "core/rgb565.h"

#include "lvgl.h"

#include <stddef.h>

/*
 * A pixel's three colours apart in one word, green at bit 21, red at 11, blue at 0, with room
 * above each for a colour 16 times over, a sum of sixteenths
 */
#define SPREAD_MASK 0x07e0f81fu

/* Half of 16, for each colour: to round a sum of sixteenths */
#define SPREAD_HALF (8u << 21 | 8u << 11 | 8u)

static inline uint32_t spread(uint16_t c)
{
	return (c | (uint32_t)c << 16) & SPREAD_MASK;
}

/* A spread pixel back together */
static inline uint16_t unspread(uint32_t v)
{
	return (uint16_t)(v | v >> 16);
}

/*
 * A sum of sixteenths of spread pixels, weights that add up to 16, divided by 16, each colour
 * rounded: what comes down from a colour into the gap below it stays out of the mask
 */
static inline uint32_t sixteenths(uint32_t sum)
{
	return ((sum + SPREAD_HALF) >> 4) & SPREAD_MASK;
}

/*
 * Where in pixel k of a side of m, scaled from a side of n, the edge t of the n falls, in
 * sixteenths of that pixel, rounded, 0 before it and 16 after: pixel k covers the n from
 * k * n / m to (k + 1) * n / m, and the weight of pixel t of the n in it is edge(t + 1) - edge(t),
 * as much of it as is covered. The weights of a pixel add up to 16 exactly.
 */
static inline int32_t edge(int32_t k, int32_t n, int32_t m, int32_t t)
{
	int32_t at = t * m - k * n;

	if (at <= 0)
		return 0;
	if (at >= n)
		return 16;
	return (16 * at + n / 2) / n;
}

/* The pixels of the n that pixel k covers, from x0 to x1, before x1 */
static inline void span(int32_t k, int32_t n, int32_t m, int32_t *x0, int32_t *x1)
{
	*x0 = k * n / m;
	*x1 = ((k + 1) * n + m - 1) / m;
}

/*
 * Pixel k's weights, without those of 0 at either end: the first pixel of the n in *first and the
 * weights in w[]; returns how many
 */
static int32_t weights(int32_t k, int32_t n, int32_t m, int32_t *first, uint8_t *w)
{
	int32_t t0, t1, count = 0;

	span(k, n, m, &t0, &t1);
	while (t0 < t1 - 1 && edge(k, n, m, t0 + 1) == 0)
		t0++;
	while (t1 > t0 + 1 && edge(k, n, m, t1 - 1) == 16)
		t1--;
	for (int32_t t = t0; t < t1; t++)
		w[count++] = (uint8_t)(edge(k, n, m, t + 1) - edge(k, n, m, t));
	*first = t0;
	return count;
}

/* The most pixels of a side of n any pixel of a side of m covers */
static int32_t taps_max(int32_t n, int32_t m)
{
	return (n + m - 1) / m + 1;
}

/*
 * With the columns' weights worked out once, in xw[] (xn[] of them for each column of dst, from
 * xf[]), and a row of sums in col[]
 */
static void shrink_rows(const uint8_t *src, uint32_t sstride, int32_t sw, int32_t sh, uint8_t *dst,
			uint32_t dstride, int32_t w, int32_t h, uint32_t *col, const int16_t *xf,
			const uint16_t *xn, const uint8_t *xw, uint8_t *yw)
{
	for (int32_t y = 0; y < h; y++) {
		uint16_t *out = (uint16_t *)(dst + (size_t)y * dstride);
		const uint8_t *wx = xw;
		int32_t y0, ny = weights(y, sh, h, &y0, yw);
		const uint16_t *in = (const uint16_t *)(src + (size_t)y0 * sstride);

		/* A row of the source as it is, or the sums of the rows, the last one's divided */
		if (ny == 1) {
			for (int32_t sx = 0; sx < sw; sx++)
				col[sx] = spread(in[sx]);
		} else {
			for (int32_t sx = 0; sx < sw; sx++)
				col[sx] = yw[0] * spread(in[sx]);
		}
		for (int32_t k = 1; k < ny; k++) {
			uint32_t wk = yw[k];

			in = (const uint16_t *)((const uint8_t *)in + sstride);
			if (k < ny - 1) {
				for (int32_t sx = 0; sx < sw; sx++)
					col[sx] += wk * spread(in[sx]);
			} else {
				for (int32_t sx = 0; sx < sw; sx++)
					col[sx] = sixteenths(col[sx] + wk * spread(in[sx]));
			}
		}
		for (int32_t x = 0; x < w; x++) {
			const uint32_t *c = col + xf[x];
			uint32_t sum = 0;

			for (int32_t k = 0; k < xn[x]; k++)
				sum += wx[k] * c[k];
			wx += xn[x];
			out[x] = unspread(sixteenths(sum));
		}
	}
}

/* Without memory for the weights: each pixel of dst on its own, the same sums */
static void shrink_pixels(const uint8_t *src, uint32_t sstride, int32_t sw, int32_t sh,
			  uint8_t *dst, uint32_t dstride, int32_t w, int32_t h)
{
	for (int32_t y = 0; y < h; y++) {
		uint16_t *out = (uint16_t *)(dst + (size_t)y * dstride);
		int32_t y0, y1;

		span(y, sh, h, &y0, &y1);
		for (int32_t x = 0; x < w; x++) {
			int32_t x0, x1;
			uint32_t sum = 0;

			span(x, sw, w, &x0, &x1);
			for (int32_t sx = x0; sx < x1; sx++) {
				uint32_t wx =
					(uint32_t)(edge(x, sw, w, sx + 1) - edge(x, sw, w, sx));
				uint32_t c = 0;

				for (int32_t sy = y0; sy < y1; sy++) {
					const uint16_t *row =
						(const uint16_t *)(src + (size_t)sy * sstride);

					c += (uint32_t)(edge(y, sh, h, sy + 1) -
							edge(y, sh, h, sy)) *
					     spread(row[sx]);
				}
				sum += wx * sixteenths(c);
			}
			out[x] = unspread(sixteenths(sum));
		}
	}
}

void gui_rgb565_shrink(const uint8_t *src, uint32_t sstride, int32_t sw, int32_t sh, uint8_t *dst,
		       uint32_t dstride, int32_t w, int32_t h)
{
	uint32_t *col;
	int16_t *xf;
	uint16_t *xn;
	uint8_t *xw, *yw;
	size_t size;

	if (sw <= 0 || sh <= 0 || w <= 0 || h <= 0)
		return;
	/*
	 * The sums of a row, the first column and how many for each pixel, all the columns'
	 * weights, each pixel of src in at most two parts, and one row's
	 */
	size = (size_t)sw * sizeof(*col) + (size_t)w * (sizeof(*xf) + sizeof(*xn)) +
	       (size_t)(sw + w) + (size_t)taps_max(sh, h);
	col = lv_malloc(size);
	if (col == NULL) {
		shrink_pixels(src, sstride, sw, sh, dst, dstride, w, h);
		return;
	}
	xf = (int16_t *)(col + sw);
	xn = (uint16_t *)(xf + w);
	xw = (uint8_t *)(xn + w);
	yw = xw + sw + w;
	for (int32_t x = 0, at = 0; x < w; x++) {
		int32_t x0;

		xn[x] = (uint16_t)weights(x, sw, w, &x0, xw + at);
		xf[x] = (int16_t)x0;
		at += xn[x];
	}
	shrink_rows(src, sstride, sw, sh, dst, dstride, w, h, col, xf, xn, xw, yw);
	lv_free(col);
}
