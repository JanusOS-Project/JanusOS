// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * gui tests: gui/blur.h against the same worked out the plain way, a colour of a pixel at a time
 * and with fractions, for pictures of any size and stride; that a picture of one colour keeps it
 * and one between two colours has both; that its rows can be had one after the other; and how much
 * of the work one step does.
 */
#include "harness.h"

#include "gui/blur.h"
#include "osal/mem.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <zephyr/kernel.h>

#define CELL 8
/* How far a colour of the result may be from the one worked out here, of the way from one colour
 * of RGB565 to the next, before the thresholds make it one of the two */
#define NEAR 0.03f

/* A picture with so many pixels more in a row than it is wide, which nobody may touch */
struct picture {
	lv_draw_buf_t buf;
	uint16_t *px;
	int32_t w, h, stride;
};

static bool picture_new(struct picture *p, int32_t w, int32_t h, int32_t more)
{
	size_t bytes = (size_t)(w + more) * h * sizeof(*p->px);

	*p = (struct picture){ .px = osal_malloc_aligned(64, bytes), .w = w, .h = h };
	p->stride = w + more;
	CHECK(p->px != NULL);
	if (!p->px)
		return false;
	for (int32_t i = 0; i < p->stride * h; i++)
		p->px[i] = 0x1234;
	p->buf.header.magic = LV_IMAGE_HEADER_MAGIC;
	p->buf.header.cf = LV_COLOR_FORMAT_RGB565;
	p->buf.header.w = (uint16_t)w;
	p->buf.header.h = (uint16_t)h;
	p->buf.header.stride = (uint16_t)(p->stride * 2);
	p->buf.data = (uint8_t *)p->px;
	p->buf.data_size = (uint32_t)bytes;
	return true;
}

/* Noise in large and in small patches, white and black among it */
static void fill_noise(struct picture *p)
{
	uint32_t seed = 7;

	for (int32_t y = 0; y < p->h; y++) {
		for (int32_t x = 0; x < p->w; x++) {
			seed = seed * 1103515245u + 12345u;
			p->px[y * p->stride + x] =
				(x / 60 + y / 60) % 3 == 0 ? 0xffff :
				(x / 60 + y / 60) % 3 == 1 ? 0x0861 :
							     (uint16_t)(seed >> 16);
		}
	}
}

/* Colour c (0 red, 1 green, 2 blue) of an RGB565 pixel, 0 to 1 */
static float colour(uint16_t p, int c)
{
	return c == 0 ? (p >> 11) / 31.f : c == 1 ? (p >> 5 & 0x3f) / 63.f : (p & 0x1f) / 31.f;
}

/* The copy at an eighth, three colours a pixel */
static void reduced(const struct picture *src, const struct picture *dst, float *out, int32_t w,
		    int32_t h)
{
	/* What of the source has the shape of the result */
	int32_t sw = src->w, sh = src->h;
	int32_t left, top;

	if (sw * dst->h > sh * dst->w)
		sw = LV_MAX(1, sh * dst->w / dst->h);
	else
		sh = LV_MAX(1, sw * dst->h / dst->w);
	left = (src->w - sw) / 2;
	top = (src->h - sh) / 2;
	for (int32_t y = 0; y < h; y++) {
		int32_t y0 = y * CELL * sh / dst->h;
		int32_t y1 = LV_MAX(y0 + 1, LV_MIN((y + 1) * CELL, dst->h) * sh / dst->h);

		for (int32_t x = 0; x < w; x++) {
			int32_t x0 = x * CELL * sw / dst->w;
			int32_t x1 = LV_MAX(x0 + 1, LV_MIN((x + 1) * CELL, dst->w) * sw / dst->w);

			for (int c = 0; c < 3; c++) {
				float sum = 0;

				for (int32_t sy = y0; sy < y1; sy++)
					for (int32_t sx = x0; sx < x1; sx++)
						sum += colour(src->px[(top + sy) * src->stride +
								      left + sx],
							      c);
				out[(y * w + x) * 3 + c] = sum / (float)((x1 - x0) * (y1 - y0));
			}
		}
	}
}

/* One box along a side of the copy, each value a mean worked out by itself */
static void boxed(float *px, float *copy, int32_t w, int32_t h, int32_t reach, bool down)
{
	memcpy(copy, px, (size_t)w * h * 3 * sizeof(*px));
	for (int32_t y = 0; y < h; y++) {
		for (int32_t x = 0; x < w; x++) {
			for (int c = 0; c < 3; c++) {
				float sum = 0;

				for (int32_t k = -reach; k <= reach; k++) {
					int32_t sx = down ? x : LV_CLAMP(0, x + k, w - 1);
					int32_t sy = down ? LV_CLAMP(0, y + k, h - 1) : y;

					sum += copy[(sy * w + sx) * 3 + c];
				}
				px[(y * w + x) * 3 + c] = sum / (float)(2 * reach + 1);
			}
		}
	}
}

/* The reach of three boxes whose variance, and that of the reduction and the enlargement, is the
 * nearest to the radius asked for: tried out */
static void reaches(int32_t out[3], unsigned radius)
{
	float best = 1e9f, want = (float)(radius * radius) / (CELL * CELL);

	for (int32_t r = 0; r < 20; r++) {
		for (int32_t wide = 0; wide < 3; wide++) {
			float d = (float)(2 * r + 1), e = d + 2;
			float has = ((3 - wide) * (d * d - 1) + wide * (e * e - 1)) / 12 + .25f;

			if (fabsf(has - want) >= best)
				continue;
			best = fabsf(has - want);
			for (int32_t i = 0; i < 3; i++)
				out[i] = r + (i < wide);
		}
	}
}

static void changed(float *px, int32_t count, const struct gui_blur_look *look)
{
	for (int32_t i = 0; i < count; i++, px += 3) {
		float gray = (px[0] * 54 + px[1] * 183 + px[2] * 19) / 256;

		for (int c = 0; c < 3; c++) {
			float v = gray + (px[c] - gray) * look->colour / 256;

			px[c] = LV_CLAMP(0.f, v, 1.f) * look->light / 256;
		}
	}
}

/* Colour c between four of the copy's pixels, of 31 or 63, in the middle of the 4 pixels of a row
 * that have it together */
static float between(const float *px, int32_t w, int32_t h, int32_t x, int32_t y, int c)
{
	int32_t ax = LV_MAX(0, 2 * (x / 4 * 4 + 2) - CELL), ay = LV_MAX(0, 2 * y + 1 - CELL);
	int32_t x0 = ax / (2 * CELL), y0 = ay / (2 * CELL);
	int32_t x1 = LV_MIN(x0 + 1, w - 1), y1 = LV_MIN(y0 + 1, h - 1);
	float fx = (float)(ax % (2 * CELL)) / (2 * CELL),
	      fy = (float)(ay % (2 * CELL)) / (2 * CELL);
	float a = px[(y0 * w + x0) * 3 + c] * (1 - fy) + px[(y1 * w + x0) * 3 + c] * fy;
	float b = px[(y0 * w + x1) * 3 + c] * (1 - fy) + px[(y1 * w + x1) * 3 + c] * fy;

	return (a * (1 - fx) + b * fx) * (c == 1 ? 63 : 31);
}

/* Whether each pixel is one of the two colours that the one worked out is between, by the
 * threshold of its place; and nothing but the picture was written */
static void compare(const struct picture *src, const struct picture *dst,
		    const struct gui_blur_look *look)
{
	static const uint8_t order[4][4] = {
		{ 0, 8, 2, 10 }, { 12, 4, 14, 6 }, { 3, 11, 1, 9 }, { 15, 7, 13, 5 }
	};
	int32_t w = (dst->w + CELL - 1) / CELL, h = (dst->h + CELL - 1) / CELL;
	size_t bytes = (size_t)w * h * 3 * sizeof(float);
	float *px = osal_malloc(bytes), *copy = osal_malloc(bytes), worst = 0;
	int32_t reach[3];
	int wrong = 0;

	CHECK(px != NULL && copy != NULL);
	if (!px || !copy)
		return;
	reduced(src, dst, px, w, h);
	reaches(reach, look->radius);
	for (int i = 0; i < 3; i++) {
		boxed(px, copy, w, h, reach[i], false);
		boxed(px, copy, w, h, reach[i], true);
	}
	changed(px, w * h, look);
	for (int32_t y = 0; y < dst->h; y++) {
		for (int32_t x = 0; x < dst->w; x++) {
			uint16_t p = dst->px[y * dst->stride + x];

			for (int c = 0; c < 3; c++) {
				float is = c == 0 ? p >> 11 : c == 1 ? p >> 5 & 0x3f : p & 0x1f;
				float want = between(px, w, h, x, y, c);
				/* The colour is the whole part of the one wanted and this */
				float t = (order[y & 3][x & 3] + .5f) / 16;
				float off = LV_MAX(is - (want + t), want + t - (is + 1));

				worst = LV_MAX(worst, off);
				wrong += off > NEAR;
			}
		}
		for (int32_t x = dst->w; x < dst->stride; x++)
			wrong += dst->px[y * dst->stride + x] != 0x1234;
	}
	if (wrong)
		printf("  %d by %d to %d by %d: %d colours wrong, by up to %d thousandths\n",
		       (int)src->w, (int)src->h, (int)dst->w, (int)dst->h, wrong,
		       (int)(worst * 1000));
	CHECK_EQ(wrong, 0);
	osal_free(px);
	osal_free(copy);
}

/* The longest step and all of them, in instructions: one each ns of the machine's (prj.conf) */
struct cost {
	uint32_t longest, all, steps;
};

static struct cost run(const struct picture *src, struct picture *dst,
		       const struct gui_blur_look *look)
{
	struct gui_blur_job job = { 0 };
	struct cost cost = { 0 };
	size_t before = osal_heap_used();
	int rc;

	CHECK_EQ(gui_blur_start(&job, &src->buf, &dst->buf, look), 0);
	do {
		uint32_t start = k_cycle_get_32(), took;

		rc = gui_blur_step(&job);
		took = k_cyc_to_ns_floor32(k_cycle_get_32() - start);
		cost.longest = LV_MAX(cost.longest, took);
		cost.all += took;
		cost.steps++;
	} while (rc == 0 && cost.steps < 1000);
	CHECK_EQ(rc, 1);
	CHECK_EQ(gui_blur_step(&job), -1);
	CHECK_EQ(osal_heap_used(), before);
	return cost;
}

static void check_sizes(void)
{
	static const struct {
		int16_t sw, sh, smore, w, h, more;
		struct gui_blur_look look;
	} cases[] = {
		/* A whole screen, and a small square picture made much larger */
		{ 410, 494, 0, 410, 494, 0, { 22, 128, 346 } },
		{ 200, 200, 8, 410, 494, 6, { 40, 118, 256 } },
		/* A picture kept at a quarter, one across, one that is larger */
		{ 103, 124, 1, 410, 494, 0, { 22, 128, 346 } },
		{ 300, 90, 3, 97, 203, 5, { 22, 256, 256 } },
		{ 410, 494, 0, 33, 40, 2, { 8, 200, 0 } },
		/* The smallest */
		{ 1, 1, 0, 1, 1, 3, { 22, 256, 256 } },
		{ 410, 494, 0, 1, 1, 0, { 22, 256, 256 } },
		{ 1, 1, 5, 9, 8, 1, { 22, 128, 256 } },
		{ 3, 2, 0, 17, 40, 1, { 12, 256, 1024 } },
		{ 5, 60, 0, 60, 5, 0, { 5, 256, 256 } },
		/* As little and as much as there is */
		{ 64, 64, 0, 130, 130, 2, { 0, 256, 256 } },
		{ 64, 64, 0, 130, 130, 2, { GUI_BLUR_RADIUS_MAX, 256, 256 } },
	};

	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		struct picture src, dst;

		if (!picture_new(&src, cases[i].sw, cases[i].sh, cases[i].smore) ||
		    !picture_new(&dst, cases[i].w, cases[i].h, cases[i].more))
			return;
		fill_noise(&src);
		run(&src, &dst, &cases[i].look);
		compare(&src, &dst, &cases[i].look);
		osal_free(src.px);
		osal_free(dst.px);
	}
}

/* A colour stays what it is, the brightest and the darkest too, up to the edges */
static void check_flat(void)
{
	static const uint16_t colours[] = { 0, 0xffff, 0xf800, 0x07e0, 0x001f, 0x8410, 0x0821 };
	struct picture src, dst;
	int wrong = 0;

	if (!picture_new(&src, 50, 50, 0) || !picture_new(&dst, 50, 50, 0))
		return;
	for (size_t i = 0; i < sizeof(colours) / sizeof(colours[0]); i++) {
		for (int32_t k = 0; k < 2500; k++)
			src.px[k] = colours[i];
		run(&src, &dst, &(struct gui_blur_look){ 22, 256, 256 });
		for (int32_t k = 0; k < 2500; k++)
			wrong += dst.px[k] != colours[i];
	}
	CHECK_EQ(wrong, 0);
	/* Halved, 21 of 31 is between 10 and 11: as many pixels have the one as the other */
	for (int32_t k = 0; k < 2500; k++)
		src.px[k] = 21;
	run(&src, &dst, &(struct gui_blur_look){ 22, 128, 256 });
	for (int32_t k = 0; k < 2500; k++) {
		if (k % 50 < 48 && k / 50 < 48)
			wrong += dst.px[k] == 10 ? 1 : dst.px[k] == 11 ? -1 : 10000;
	}
	CHECK_EQ(wrong, 0);
	osal_free(src.px);
	osal_free(dst.px);
}

/* No step is long, for a screen or a small picture, and all are together what a press can wait */
static void check_cost(void)
{
	struct picture src, dst;

	if (!picture_new(&src, 410, 494, 0) || !picture_new(&dst, 410, 494, 0))
		return;
	fill_noise(&src);
	for (int i = 0; i < 2; i++) {
		struct cost cost = run(&src, &dst, &(struct gui_blur_look){ 22, 128, 346 });

		printf("  %d by %d: %u steps, %u thousand instructions, at most %u in one\n",
		       (int)src.w, (int)src.h, (unsigned)cost.steps, (unsigned)(cost.all / 1000),
		       (unsigned)(cost.longest / 1000));
		CHECK(cost.longest < 800000);
		CHECK(cost.all < 8000000);
		src.buf.header.w = src.buf.header.h = 200;
		src.w = src.h = 200;
	}
	osal_free(src.px);
	osal_free(dst.px);
}

/* Made as far down as somebody asks, once the source is not needed any more: the same picture, and
 * no row further down is touched before */
static void check_rows(void)
{
	static const int32_t asked[] = { 0, 1, 33, 33, 20, 100, 400, 493, 494 };
	const struct gui_blur_look look = { 22, 128, 346 };
	struct gui_blur_job job = { 0 };
	struct picture src, dst, whole;
	size_t before = osal_heap_used();
	int32_t done = 0;
	int wrong = 0;

	if (!picture_new(&src, 410, 494, 0) || !picture_new(&dst, 410, 494, 0) ||
	    !picture_new(&whole, 410, 494, 0))
		return;
	before = osal_heap_used();
	fill_noise(&src);
	run(&src, &whole, &look);
	CHECK(!gui_blur_soft(&job));
	CHECK_EQ(gui_blur_rows(&job, 10), -1);
	CHECK_EQ(gui_blur_start(&job, &src.buf, &dst.buf, &look), 0);
	CHECK(!gui_blur_soft(&job));
	CHECK_EQ(gui_blur_rows(&job, 10), -1);
	while (!gui_blur_soft(&job))
		CHECK_EQ(gui_blur_step(&job), 0);
	/* That step may have gone on with the first rows */
	while (done < dst.h && dst.px[done * dst.stride] != 0x1234)
		done++;
	CHECK(done < 100);
	memset(src.px, 0, (size_t)src.stride * src.h * 2);
	for (size_t i = 0; i < sizeof(asked) / sizeof(asked[0]); i++) {
		CHECK_EQ(gui_blur_rows(&job, asked[i]), asked[i] == dst.h);
		done = LV_MAX(done, asked[i]);
		for (int32_t k = 0; k < dst.stride * dst.h; k++)
			wrong += dst.px[k] != (k < done * dst.stride ? whole.px[k] : 0x1234);
	}
	CHECK_EQ(wrong, 0);
	CHECK(!gui_blur_soft(&job));
	CHECK_EQ(gui_blur_step(&job), -1);
	CHECK_EQ(osal_heap_used(), before);
	osal_free(src.px);
	osal_free(dst.px);
	osal_free(whole.px);
}

static void check_refusals(void)
{
	const struct gui_blur_look fine = { 22, 128, 256 };
	struct gui_blur_job job = { 0 };
	struct picture src, dst;
	size_t before;

	if (!picture_new(&src, 20, 20, 0) || !picture_new(&dst, 20, 20, 0))
		return;
	before = osal_heap_used();
	CHECK_EQ(gui_blur_step(&job), -1);
	CHECK_EQ(gui_blur_start(&job, NULL, &dst.buf, &fine), -1);
	CHECK_EQ(gui_blur_start(&job, &src.buf, &dst.buf,
				&(struct gui_blur_look){ GUI_BLUR_RADIUS_MAX + 1, 128, 256 }),
		 -1);
	CHECK_EQ(gui_blur_start(&job, &src.buf, &dst.buf, &(struct gui_blur_look){ 22, 257, 256 }),
		 -1);
	src.buf.header.cf = LV_COLOR_FORMAT_ARGB8888;
	CHECK_EQ(gui_blur_start(&job, &src.buf, &dst.buf, &fine), -1);
	src.buf.header.cf = LV_COLOR_FORMAT_RGB565;
	/* Given up on the way, by hand and by the next one */
	CHECK_EQ(gui_blur_start(&job, &src.buf, &dst.buf, &fine), 0);
	CHECK_EQ(gui_blur_start(&job, &src.buf, &dst.buf, &fine), 0);
	gui_blur_cancel(&job);
	gui_blur_cancel(&job);
	CHECK_EQ(gui_blur_step(&job), -1);
	CHECK_EQ(osal_heap_used(), before);
	osal_free(src.px);
	osal_free(dst.px);
}

void test_blur(void)
{
	check_refusals();
	check_flat();
	check_sizes();
	check_rows();
	check_cost();
}
