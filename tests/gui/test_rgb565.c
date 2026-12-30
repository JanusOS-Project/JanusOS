// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * gui tests: gui_rgb565_shrink() against the average worked out the plain way, a pixel and a
 * colour at a time, each pixel of the source counted for as much of it as is covered, for
 * pictures of noise kept as they are, shrunk by the zoom's steps, by more, to a face's small
 * picture, and grown.
 */
#include "harness.h"

#include "core/rgb565.h"
#include "lvgl.h"
#include "src/draw/sw/blend/lv_draw_sw_blend_private.h"
#include "src/draw/sw/blend/lv_draw_sw_blend_to_rgb565.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*
 * How much of pixel t of a side of n pixel k of a side of m covers, in sixteenths: the steps
 * between where its edges fall in pixel k, from k * n / m to (k + 1) * n / m, rounded
 */
static int32_t weight(int32_t k, int32_t n, int32_t m, int32_t t)
{
	int32_t lo = LV_CLAMP(0, t * m - k * n, n), hi = LV_CLAMP(0, (t + 1) * m - k * n, n);

	return (16 * hi + n / 2) / n - (16 * lo + n / 2) / n;
}

/* Colour c (0 red, 1 green, 2 blue) of an RGB565 pixel */
static uint32_t colour(uint16_t p, int c)
{
	return c == 0 ? p >> 11 : c == 1 ? (p >> 5) & 0x3f : p & 0x1f;
}

/*
 * Pixel x, y of src, sw wide and sh high, as it should come out at w by h, a colour at a time:
 * down, each column of the source the sum of its pixels, each counted for as many sixteenths of
 * the pixel as it covers, and divided by 16, rounded; then along, the same of those
 */
static uint16_t expected(const uint16_t *src, int32_t sw, int32_t sh, int32_t w, int32_t h,
			 int32_t x, int32_t y)
{
	uint32_t out[3];

	for (int c = 0; c < 3; c++) {
		uint32_t sum = 0;

		/* The pixels of the source where x and y start and end, and between */
		for (int32_t sx = x * sw / w; sx <= (x + 1) * sw / w && sx < sw; sx++) {
			uint32_t down = 0;
			int32_t wx = weight(x, sw, w, sx);

			for (int32_t sy = y * sh / h; sy <= (y + 1) * sh / h && sy < sh; sy++)
				down += (uint32_t)weight(y, sh, h, sy) *
					colour(src[sy * sw + sx], c);
			sum += (uint32_t)wx * ((down + 8) / 16);
		}
		out[c] = (sum + 8) / 16;
	}
	return (uint16_t)(out[0] << 11 | out[1] << 5 | out[2]);
}

/*
 * src of sw by sh shrunk to w by h, into rows two pixels wider than w: the result exact, and
 * nothing written past w
 */
static void check_shrink(const uint16_t *src, int32_t sw, int32_t sh, int32_t w, int32_t h)
{
	int32_t stride = w + 2;
	uint16_t *dst = lv_malloc((size_t)stride * h * sizeof(*dst));
	int wrong = 0;

	CHECK(dst != NULL);
	if (dst == NULL)
		return;
	for (int32_t i = 0; i < stride * h; i++)
		dst[i] = 0x1234;
	gui_rgb565_shrink((const uint8_t *)src, (uint32_t)sw * 2, sw, sh, (uint8_t *)dst,
			  (uint32_t)stride * 2, w, h);
	for (int32_t y = 0; y < h; y++) {
		for (int32_t x = 0; x < w; x++)
			wrong += dst[y * stride + x] != expected(src, sw, sh, w, h, x, y);
		wrong += dst[y * stride + w] != 0x1234 || dst[y * stride + w + 1] != 0x1234;
	}
	if (wrong)
		printf("  %d by %d to %d by %d: %d pixels wrong\n", (int)sw, (int)sh, (int)w,
		       (int)h, wrong);
	CHECK_EQ(wrong, 0);
	lv_free(dst);
}

/* src of sw by sh shrunk to w by h in a copy of itself, over itself: the same as into dst */
static void check_in_place(const uint16_t *src, int32_t sw, int32_t sh, int32_t w, int32_t h)
{
	uint16_t *buf = lv_malloc((size_t)sw * sh * sizeof(*buf));
	int wrong = 0;

	CHECK(buf != NULL);
	if (buf == NULL)
		return;
	memcpy(buf, src, (size_t)sw * sh * sizeof(*buf));
	gui_rgb565_shrink((const uint8_t *)buf, (uint32_t)sw * 2, sw, sh, (uint8_t *)buf,
			  (uint32_t)sw * 2, w, h);
	for (int32_t y = 0; y < h; y++)
		for (int32_t x = 0; x < w; x++)
			wrong += buf[y * sw + x] != expected(src, sw, sh, w, h, x, y);
	if (wrong)
		printf("  %d by %d to %d by %d over itself: %d pixels wrong\n", (int)sw, (int)sh,
		       (int)w, (int)h, wrong);
	CHECK_EQ(wrong, 0);
	lv_free(buf);
}

/* Exercise LVGL's actual fill hook, including misaligned starts, row
 * padding, both pixel lanes and every quantized opacity. */
static void check_dimming(void)
{
	uint16_t buf[2][131];
	lv_draw_sw_blend_fill_dsc_t fill = {
		.dest_buf = &buf[0][1],
		.dest_w = 129,
		.dest_h = 2,
		.dest_stride = sizeof(buf[0]),
		.color = lv_color_black(),
	};
	unsigned wrong = 0;

	for (unsigned weight = 0; weight <= 32; weight++) {
		fill.opa = LV_CLAMP(3, (int)weight * 8, 252);
		for (unsigned base = 0; base < 65536; base += 128) {
			for (int y = 0; y < 2; y++) {
				for (int x = 0; x < 131; x++)
					buf[y][x] = (uint16_t)(base + x - 1);
			}
			lv_draw_sw_blend_color_to_rgb565(&fill);
			for (int y = 0; y < 2; y++) {
				for (int x = 0; x < 131; x++) {
					uint16_t value = (uint16_t)(base + x - 1);

					if (x && x <= fill.dest_w)
						value = lv_color_16_16_mix(0, value, fill.opa);
					wrong += buf[y][x] != value;
				}
			}
		}
	}
	CHECK_EQ(wrong, 0);
}

void test_rgb565(void)
{
	static const int32_t sizes[][2] = {
		/* As it is; as the zoom: to the card, steps of it, to a half, a pixel less */
		{ 205, 247 },
		{ 135, 163 },
		{ 188, 226 },
		{ 160, 190 },
		{ 102, 123 },
		{ 204, 246 },
		/* By 2 to 7 */
		{ 100, 80 },
		{ 50, 45 },
		{ 30, 36 },
		/* Grown, and to a pixel */
		{ 210, 250 },
		{ 1, 1 },
	};
	/* Half the screen, for the tests' memory */
	int32_t sw = 205, sh = 247;
	uint16_t *src = lv_malloc((size_t)sw * sh * sizeof(*src));
	uint32_t seed = 1;

	check_dimming();
	CHECK(src != NULL);
	if (src == NULL)
		return;
	/* Noise, with white and black among it, the largest sums and the smallest */
	for (int32_t i = 0; i < sw * sh; i++) {
		seed = seed * 1103515245u + 12345u;
		src[i] = i % 7 == 0 ? 0xffff : i % 11 == 0 ? 0 : (uint16_t)(seed >> 16);
	}
	for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++)
		check_shrink(src, sw, sh, sizes[i][0], sizes[i][1]);
	/* Over itself, as the zoom leaves its source: to the card, and to a half */
	check_in_place(src, sw, sh, 188, 226);
	check_in_place(src, sw, sh, 102, 123);
	lv_free(src);
}
