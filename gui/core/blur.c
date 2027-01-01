// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Make a picture soft (gui/blur.h). The source is averaged into a copy at an eighth of the result's
 * size with 16 bits a colour; three passes of a box along and down that copy come close to a
 * Gaussian; its light and colours are changed; and the result is that copy enlarged, each pixel
 * between four of the copy's.
 *
 * A pixel of the copy stands for CELL by CELL pixels of the result, exactly: where the result's
 * side is no multiple of CELL the last one reaches over the edge.
 *
 * A row of the result is written GROUP pixels at a time. They have one colour with 4 bits below
 * those of RGB565, and which of them take the next brighter one for that is looked up for all of
 * them at once. In a picture as soft as this one the colours of neighbours differ by less.
 */
#include "gui/blur.h"

#include "osal/mem.h"

#include <stdbool.h>
#include <string.h>

#define CELL	 8
#define GROUP	 (CELL / 2)
#define CHANNELS 3
/* Pixels whose sum still tells their blue from their red, and half of whose greens have room below
 * those of the other half */
#define SUMMED 64

/*
 * How much of the work is one step, in instructions, and what each part takes of them: a pixel of
 * the source read, and each row of those that make one of the copy; a colour of the copy through
 * one pass, and changed; a pixel of the result written (test_blur.c counts a step's). The watch has
 * about 240000 cycles in a ms, and waits for the PSRAM besides: this is 3 to 4 ms
 */
#define STEP_COST  600000
#define READ_COST  7
#define RUN_COST   28
#define PASS_COST  16
#define LOOK_COST  27
#define WRITE_COST 14

/* The colours in 16 bits: a value of RGB565 times these */
#define UNIT_5 2114u
#define UNIT_6 1040u

enum stage {
	STAGE_OVER,
	STAGE_REDUCE,
	STAGE_PASS,
	STAGE_LOOK,
	STAGE_ENLARGE,
};

struct gui_blur_work {
	/* The copy's size, its pixels, and a line of it with its ends repeated, which is a row
	 * between two of the copy's later */
	int32_t w, h;
	uint16_t *px, *line;
	/* For a row of a square of GROUP by GROUP pixels, and how many 16ths of the way to the next
	 * brighter colour are wanted: a 1 for each of its pixels that has it, two to a word */
	uint32_t brighter[GROUP][16][2];
	/* The part of the source that is shown, and where each column of the copy begins in it */
	int32_t x0, y0, sw, sh;
	uint16_t *columns;
	/* The boxes reach this far on both sides */
	uint8_t reach[3];
};

/* In which order the pixels of a square take the brighter of two neighbouring colours as the colour
 * wanted goes from the one to the other */
static const uint8_t order[GROUP][GROUP] = {
	{ 0, 8, 2, 10 },
	{ 12, 4, 14, 6 },
	{ 3, 11, 1, 9 },
	{ 15, 7, 13, 5 },
};

void gui_blur_cancel(struct gui_blur_job *job)
{
	osal_free(job->work);
	*job = (struct gui_blur_job){ 0 };
}

/*
 * Three boxes of an odd width each whose variances add up to that of the radius, as closely as odd
 * widths can. A box of width d has (d * d - 1) / 12. Averaging CELL pixels to one and going from
 * one to the next in a line are a quarter of CELL * CELL already
 */
static void boxes(uint8_t reach[3], unsigned radius)
{
	unsigned variance = LV_MAX(radius * radius, CELL * CELL / 4) - CELL * CELL / 4;
	/* 12 times what is left, in pixels of the copy */
	unsigned want = (12 * variance + CELL * CELL / 2) / (CELL * CELL), wide = 0;
	unsigned d = 1, narrow, more;

	while (3 * ((d + 2) * (d + 2) - 1) <= want)
		d += 2;
	narrow = 3 * (d * d - 1);
	/* What a box of the next width adds */
	more = (d + 2) * (d + 2) - d * d;
	while (wide < 3 && want - narrow > more / 2) {
		narrow += more;
		wide++;
		if (want < narrow)
			break;
	}
	for (unsigned i = 0; i < 3; i++)
		reach[i] = (uint8_t)(d / 2 + (i < wide));
}

/* Where a column or a row of the copy begins in the side of the source that the result's side
 * shows */
static int32_t begins(int32_t k, int32_t from, int32_t shown)
{
	return (int32_t)((int64_t)LV_MIN(k * CELL, from) * shown / from);
}

static bool usable(const lv_draw_buf_t *b)
{
	return b && b->data && b->header.cf == LV_COLOR_FORMAT_RGB565 && b->header.w &&
	       b->header.h && b->header.stride >= b->header.w * 2u;
}

int gui_blur_start(struct gui_blur_job *job, const lv_draw_buf_t *src, lv_draw_buf_t *dst,
		   const struct gui_blur_look *look)
{
	struct gui_blur_work *work;
	int32_t w, h, dw, dh;
	size_t pixels, line, size;
	unsigned reach;

	gui_blur_cancel(job);
	if (!usable(src) || !usable(dst) || look->radius > GUI_BLUR_RADIUS_MAX ||
	    look->light > 256 || look->colour > 1024)
		return -1;
	dw = dst->header.w;
	dh = dst->header.h;
	w = (dw + CELL - 1) / CELL;
	h = (dh + CELL - 1) / CELL;
	pixels = (size_t)w * h * CHANNELS;
	reach = GUI_BLUR_RADIUS_MAX / CELL + 1;
	line = LV_MAX((size_t)LV_MAX(w, h) + 2 * reach + 1, (size_t)w * CHANNELS);
	size = sizeof(*work) + (pixels + line + w + 1) * sizeof(uint16_t);
	work = osal_malloc(size);
	if (!work)
		return -1;
	work->w = w;
	work->h = h;
	work->px = (uint16_t *)(work + 1);
	work->line = work->px + pixels;
	work->columns = work->line + line;
	boxes(work->reach, look->radius);
	/* The middle of the source, in the shape of the result */
	work->sw = src->header.w;
	work->sh = src->header.h;
	if ((int64_t)work->sw * dh > (int64_t)work->sh * dw)
		work->sw = LV_MAX(1, (int32_t)((int64_t)work->sh * dw / dh));
	else
		work->sh = LV_MAX(1, (int32_t)((int64_t)work->sw * dh / dw));
	work->x0 = (src->header.w - work->sw) / 2;
	work->y0 = (src->header.h - work->sh) / 2;
	for (int32_t k = 0; k <= w; k++)
		work->columns[k] = (uint16_t)(work->x0 + begins(k, dw, work->sw));
	memset(work->brighter, 0, sizeof(work->brighter));
	for (unsigned i = 0; i < GROUP * 16 * GROUP; i++) {
		unsigned y = i / GROUP / 16, much = i / GROUP % 16, x = i % GROUP;

		if (order[y][x] + much >= 16)
			work->brighter[y][much][x / 2] |= 1u << 16 * (x % 2);
	}
	*job = (struct gui_blur_job){
		.src = src, .dst = dst, .look = *look, .work = work, .stage = STAGE_REDUCE
	};
	return 0;
}

/* The mean of so many pixels, at most unit times the largest colour, below 65536 */
static uint16_t mean(uint32_t sum, uint32_t count, uint32_t unit)
{
	if (count >> 16)
		return (uint16_t)((uint64_t)sum * unit / count);
	return (uint16_t)((sum * unit) / count);
}

/* A row of the copy: the mean of what each of its pixels covers of the source, and at least of one
 * pixel. Returns the cost */
static uint32_t reduce(const struct gui_blur_job *job, int32_t k)
{
	const struct gui_blur_work *work = job->work;
	int32_t y0 = begins(k, job->dst->header.h, work->sh);
	int32_t y1 = LV_MAX(y0 + 1, begins(k + 1, job->dst->header.h, work->sh));
	uint32_t stride = job->src->header.stride;
	const uint8_t *top = job->src->data + (size_t)(work->y0 + y0) * stride;
	uint16_t *out = work->px + (size_t)k * work->w * CHANNELS;

	for (int32_t c = 0; c < work->w; c++) {
		int32_t wide = LV_MAX(1, work->columns[c + 1] - work->columns[c]);
		const uint8_t *row = top + work->columns[c] * 2u;
		uint32_t red = 0, green = 0, blue = 0, count = (uint32_t)(wide * (y1 - y0));
		/* Of up to SUMMED pixels: all of their bits, and their green in two lanes */
		uint32_t all = 0, lanes = 0, room = SUMMED;

		for (int32_t y = y0; y < y1; y++, row += stride) {
			const uint8_t *in = row;
			uint32_t left = (uint32_t)wide;

			while (left) {
				uint32_t n = LV_MIN(left, room);

				left -= n;
				/* A single one goes where the first of two does */
				room -= (n + 1) & ~1u;
				for (; n >= 2; n -= 2, in += 4) {
					uint32_t two;

					memcpy(&two, in, sizeof(two));
					all += (two & 0xffff) + (two >> 16);
					lanes += two & 0x07e007e0;
				}
				if (n) {
					uint32_t one = *(const uint16_t *)in;

					all += one;
					lanes += one & 0x07e0;
					in += 2;
				}
				if (room && (left || y + 1 < y1))
					continue;
				/* Without the green the sum of the reds is above that of the
				 * blues */
				lanes = (lanes & 0xffff) + (lanes >> 16);
				all -= lanes;
				red += all >> 11;
				green += lanes >> 5;
				blue += all & 0x7ff;
				all = lanes = 0;
				room = SUMMED;
			}
		}
		*out++ = mean(red, count, UNIT_5);
		*out++ = mean(green, count, UNIT_6);
		*out++ = mean(blue, count, UNIT_5);
	}
	return (uint32_t)(y1 - y0) *
		       (uint32_t)(LV_MAX(work->sw, work->w) * READ_COST + work->w * RUN_COST) +
	       (uint32_t)work->w * CHANNELS * PASS_COST;
}

/* Each of n values, so far apart, becomes the mean of those up to reach away from it. Beyond the
 * ends the last one goes on */
static void box(uint16_t *px, int32_t n, int32_t apart, int32_t reach, uint16_t *line)
{
	uint32_t width = 2 * (uint32_t)reach + 1, part = UINT32_MAX / width + 1, sum = width / 2;
	const uint16_t *leaves = line, *enters = line + width;

	for (int32_t i = 0; i < reach; i++)
		line[i] = px[0];
	for (int32_t i = 0; i < n; i++)
		line[reach + i] = px[i * apart];
	for (int32_t i = 0; i <= reach; i++)
		line[reach + n + i] = px[(n - 1) * apart];
	for (uint32_t i = 0; i < width; i++)
		sum += line[i];
	for (; n; n--, px += apart) {
		*px = (uint16_t)((uint64_t)sum * part >> 32);
		sum += *enters++;
		sum -= *leaves++;
	}
}

/* Pass i of six, along the rows and down the columns by turns */
static uint32_t pass(struct gui_blur_work *work, unsigned i)
{
	int32_t reach = work->reach[i / 2], stride = work->w * CHANNELS;

	if (!reach)
		return 0;
	for (int32_t k = 0; !(i & 1) && k < work->h; k++)
		for (int32_t c = 0; c < CHANNELS; c++)
			box(work->px + k * stride + c, work->w, CHANNELS, reach, work->line);
	for (int32_t k = 0; (i & 1) && k < stride; k++)
		box(work->px + k, work->h, stride, reach, work->line);
	return (uint32_t)(stride * work->h) * PASS_COST;
}

/* The light and the colours of the copy. What comes out has 5 or 6 bits of a colour and 11 or 10
 * below them, so that there is none brighter than the brightest one */
static uint32_t change(const struct gui_blur_work *work, const struct gui_blur_look *look)
{
	uint16_t *px = work->px;
	int32_t count = work->w * work->h;

	for (int32_t i = 0; i < count; i++, px += CHANNELS) {
		int32_t gray = (px[0] * 54 + px[1] * 183 + px[2] * 19) >> 8;

		for (int32_t c = 0; c < CHANNELS; c++) {
			int32_t v = gray + (px[c] - gray) * look->colour / 256;

			v = LV_CLAMP(0, v, 65535) * look->light >> 8;
			px[c] = (uint16_t)(v - (v >> (c == 1 ? 6 : 5)));
		}
	}
	return (uint32_t)count * CHANNELS * LOOK_COST;
}

/* A row of the result */
static void enlarge(const struct gui_blur_job *job, int32_t y)
{
	const struct gui_blur_work *work = job->work;
	uint8_t *out = job->dst->data + (size_t)y * job->dst->header.stride;
	int32_t left = job->dst->header.w, stride = work->w * CHANNELS;
	/* From the middle of one row of the copy to that of the next, in halves of its pixels */
	int32_t at = LV_MAX(0, 2 * y + 1 - CELL), above = at / (2 * CELL), f = at % (2 * CELL);
	const uint16_t *a = work->px + above * stride;
	const uint16_t *b = above + 1 < work->h ? a + stride : a;
	const uint32_t (*brighter)[2] = work->brighter[y % GROUP];
	uint16_t *row = work->line;
	/* Red and blue in one word with 11 bits below their 5, green in the other with 10 below its
	 * 6; and what each goes on by in half a group */
	uint32_t rb = 0, g = 0, rb_on = 0, g_on = 0;

	for (int32_t i = 0; i < stride; i++)
		row[i] = (uint16_t)((a[i] * (2 * CELL - f) + b[i] * f) / (2 * CELL));
	/* Half a pixel of the copy at either end stays what it is. In between two groups are a
	 * quarter of the way from a pixel to the next, and three */
	for (int32_t k = 0; left > 0; k++, left -= GROUP, out += GROUP * 2) {
		const uint32_t *red, *green, *blue;
		uint32_t both, px[2];

		if (k & 1 || !k) {
			const uint16_t *p = row + k / 2 * CHANNELS;

			/* Rounded towards 0, so that no colour takes from the one above it */
			if (k && k / 2 + 1 < work->w) {
				rb_on = ((uint32_t)((p[3] - p[0]) / 4) << 16) +
					(uint32_t)((p[5] - p[2]) / 4);
				g_on = (uint32_t)((p[4] - p[1]) / 4);
			} else {
				rb_on = g_on = 0;
			}
			/* And half a 16th, as what is below that is cut off */
			rb = ((uint32_t)p[0] << 16 | p[2]) + (1u << 22 | 1u << 6) + rb_on;
			g = p[1] + (1u << 5) + g_on;
		} else {
			rb += 2 * rb_on;
			g += 2 * g_on;
		}
		both = rb >> 27 << 11 | g >> 10 << 5 | (rb & 0xffff) >> 11;
		both |= both << 16;
		red = brighter[rb >> 23 & 15];
		green = brighter[g >> 6 & 15];
		blue = brighter[rb >> 7 & 15];
		px[0] = both + (red[0] << 11) + (green[0] << 5) + blue[0];
		px[1] = both + (red[1] << 11) + (green[1] << 5) + blue[1];
		if (left >= GROUP)
			memcpy(out, px, sizeof(px));
		else
			memcpy(out, px, (size_t)left * 2);
	}
}

/* One row or pass of the stage the job is in. Returns the cost */
static uint32_t advance(struct gui_blur_job *job)
{
	struct gui_blur_work *work = job->work;
	uint32_t cost;
	int32_t rows;

	switch (job->stage) {
	case STAGE_REDUCE:
		cost = reduce(job, job->row);
		rows = work->h;
		break;
	case STAGE_PASS:
		cost = pass(work, job->row);
		rows = 6;
		break;
	case STAGE_LOOK:
		cost = change(work, &job->look);
		rows = 1;
		break;
	default:
		enlarge(job, job->row);
		cost = (uint32_t)job->dst->header.w * WRITE_COST +
		       (uint32_t)work->w * CHANNELS * PASS_COST;
		rows = job->dst->header.h;
		break;
	}
	if (++job->row == rows) {
		job->row = 0;
		job->stage++;
	}
	return cost;
}

bool gui_blur_soft(const struct gui_blur_job *job)
{
	return job->work && job->stage == STAGE_ENLARGE;
}

int gui_blur_rows(struct gui_blur_job *job, int32_t rows)
{
	if (!gui_blur_soft(job))
		return -1;
	while (job->stage == STAGE_ENLARGE && job->row < rows)
		(void)advance(job);
	if (job->stage == STAGE_ENLARGE)
		return 0;
	gui_blur_cancel(job);
	return 1;
}

int gui_blur_step(struct gui_blur_job *job)
{
	uint32_t cost = 0;

	if (!job->work)
		return -1;
	while (cost < STEP_COST) {
		cost += advance(job);
		if (job->stage > STAGE_ENLARGE) {
			gui_blur_cancel(job);
			return 1;
		}
	}
	return 0;
}
