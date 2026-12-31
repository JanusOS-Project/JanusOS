// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The pictures of the player (art.h). A cover is decoded once, into 120 KB that go right after, and
 * its middle square is brought to its size on the page.
 */
#include "art.h"

#include "datacenter/topics/phone.h"
#include "gui/blur.h"
#include "gui/jpeg.h"
#include "osal/mem.h"

#include <string.h>

/* What the drawing hardware reads without a copy starts on such an address */
#define ALIGN 64

/* The tile and the note on it */
#define TILE 0x2c2c2e
#define NOTE 0x8e8e93

/* Three bytes a pixel, blue, green and red, a row after the other */
struct picture {
	const uint8_t *pixels;
	int32_t w, h;
};

/* The color between four pixels, at 1/256 px from the middle of the first one */
static void sample(const struct picture *p, int32_t x, int32_t y, uint32_t color[3])
{
	int32_t left, top;
	uint32_t across, down;
	const uint8_t *upper, *lower;
	int next;

	x = LV_CLAMP(0, x, (p->w - 1) * 256);
	y = LV_CLAMP(0, y, (p->h - 1) * 256);
	left = x >> 8;
	top = y >> 8;
	across = (uint32_t)x & 255;
	down = (uint32_t)y & 255;
	upper = p->pixels + (top * p->w + left) * GUI_JPEG_PIXEL;
	lower = top + 1 < p->h ? upper + p->w * GUI_JPEG_PIXEL : upper;
	next = left + 1 < p->w ? GUI_JPEG_PIXEL : 0;
	for (int i = 0; i < 3; i++) {
		uint32_t a = upper[i] * (256 - across) + upper[next + i] * across;
		uint32_t b = lower[i] * (256 - across) + lower[next + i] * across;

		color[i] = (a * (256 - down) + b * down + 32768) >> 16;
	}
}

static uint16_t rgb565(uint32_t red, uint32_t green, uint32_t blue)
{
	return (uint16_t)((red >> 3) << 11 | (green >> 2) << 5 | blue >> 3);
}

/* ---------------------------------------------------------------- shapes */

/* Points in 1/8 px */
typedef bool (*shape_fn)(int32_t x, int32_t y);

/* How much of a pixel is inside a shape, 0 to 255, by 16 points of it */
static uint8_t covered(shape_fn inside, int32_t x, int32_t y)
{
	int n = 0;

	for (int i = 0; i < 16; i++)
		n += inside(x * 8 + 1 + 2 * (i & 3), y * 8 + 1 + 2 * (i >> 2));
	return (uint8_t)(n * 255 / 16);
}

static bool in_tile(int32_t x, int32_t y)
{
	const int32_t edge = ART_EDGE * 8, r = ART_RADIUS * 8;
	int32_t dx = LV_MAX3(r - x, x - (edge - r), 0), dy = LV_MAX3(r - y, y - (edge - r), 0);

	return dx * dx + dy * dy <= r * r;
}

static bool in_head(int32_t x, int32_t y, int32_t middle_x, int32_t middle_y)
{
	int32_t dx = (x - middle_x * 8) * 11, dy = (y - middle_y * 8) * 15;

	return dx * dx + dy * dy <= (15 * 11 * 8) * (15 * 11 * 8);
}

/* Two heads, their stems, and the beam that joins them, which rises to the right */
static bool in_note(int32_t x, int32_t y)
{
	int32_t beam = 58 * 8 - (x - 68 * 8) * 10 / 46;

	if (in_head(x, y, 61, 116) || in_head(x, y, 107, 106))
		return true;
	if (x < 68 * 8 || x > 122 * 8 || y < beam)
		return false;
	return y < beam + 15 * 8 || (x < 76 * 8 && y < 116 * 8) || (x > 114 * 8 && y < 106 * 8);
}

/* ---------------------------------------------------------------- the cover */

static int allocate(lv_draw_buf_t *picture, int32_t w, int32_t h, lv_color_format_t format)
{
	size_t size = (size_t)(w * h) * (format == LV_COLOR_FORMAT_RGB565A8 ? 3 : 2);
	void *pixels = osal_malloc_aligned(ALIGN, LV_ROUND_UP(size, ALIGN));

	if (pixels == NULL)
		return -1;
	*picture = (lv_draw_buf_t){
		.header = { .magic = LV_IMAGE_HEADER_MAGIC,
			    .cf = format,
			    .w = (uint32_t)w,
			    .h = (uint32_t)h,
			    .stride = (uint32_t)w * 2 },
		.data = pixels,
		.data_size = (uint32_t)size,
		.unaligned_data = pixels,
	};
	return 0;
}

/* The corners of the cover are round: its alpha, which follows its colors */
static void round_corners(uint8_t *alpha)
{
	for (int32_t y = 0; y < ART_EDGE; y++) {
		bool ends = y < ART_RADIUS || y >= ART_EDGE - ART_RADIUS;

		for (int32_t x = 0; x < ART_EDGE; x++) {
			bool corner = ends && (x < ART_RADIUS || x >= ART_EDGE - ART_RADIUS);

			*alpha++ = corner ? covered(in_tile, x, y) : LV_OPA_COVER;
		}
	}
}

/* The largest square in the middle of a picture, at the size of the cover */
static void fit(uint16_t *to, const struct picture *from)
{
	int32_t side = LV_MIN(from->w, from->h);
	int32_t left = (from->w - side) * 128, top = (from->h - side) * 128;

	for (int32_t y = 0; y < ART_EDGE; y++)
		for (int32_t x = 0; x < ART_EDGE; x++) {
			uint32_t c[3];

			sample(from, left + (2 * x + 1) * side * 128 / ART_EDGE - 128,
			       top + (2 * y + 1) * side * 128 / ART_EDGE - 128, c);
			*to++ = rgb565(c[2], c[1], c[0]);
		}
}

/* ---------------------------------------------------------------- the ground */

/* The cover much larger, soft and dark. It takes the colors alone, which come before the alpha, the
 * corners among them */
static int soften(lv_draw_buf_t *ground, const struct art *art)
{
	/* Black of 54 % over it */
	static const struct gui_blur_look look = { .radius = 40, .light = 118, .colour = 256 };
	struct gui_blur_job job = { 0 };
	lv_draw_buf_t colors = art->cover;
	int rc;

	colors.header.cf = LV_COLOR_FORMAT_RGB565;
	if (gui_blur_start(&job, &colors, ground, &look) != 0)
		return -1;
	do
		rc = gui_blur_step(&job);
	while (rc == 0);
	return rc > 0 ? 0 : -1;
}

/* ---------------------------------------------------------------- both */

int art_make(struct art *art, const uint8_t *jpeg, size_t size, int32_t w, int32_t h)
{
	struct gui_jpeg picture = { .max_w = DC_COVER_EDGE, .max_h = DC_COVER_EDGE };
	int rc = -1;

	memset(art, 0, sizeof(*art));
	picture.pixels = osal_malloc((size_t)DC_COVER_EDGE * DC_COVER_EDGE * GUI_JPEG_PIXEL);
	if (picture.pixels != NULL && gui_jpeg_decode(&picture, jpeg, size) == 0 &&
	    allocate(&art->cover, ART_EDGE, ART_EDGE, LV_COLOR_FORMAT_RGB565A8) == 0) {
		uint16_t *colors = (uint16_t *)art->cover.data;
		const struct picture whole = { picture.pixels, picture.w, picture.h };

		fit(colors, &whole);
		round_corners((uint8_t *)(colors + ART_EDGE * ART_EDGE));
		rc = 0;
	}
	osal_free(picture.pixels);
	/* The page is black without it */
	if (rc == 0 && allocate(&art->ground, w, h, LV_COLOR_FORMAT_RGB565) == 0 &&
	    soften(&art->ground, art) != 0) {
		osal_free(art->ground.unaligned_data);
		memset(&art->ground, 0, sizeof(art->ground));
	}
	return rc;
}

int art_note(struct art *art)
{
	uint16_t *colors;

	memset(art, 0, sizeof(*art));
	if (allocate(&art->cover, ART_EDGE, ART_EDGE, LV_COLOR_FORMAT_RGB565A8) != 0)
		return -1;
	colors = (uint16_t *)art->cover.data;
	for (int32_t i = 0; i < ART_EDGE * ART_EDGE; i++)
		colors[i] =
			lv_color_to_u16(lv_color_mix(lv_color_hex(NOTE), lv_color_hex(TILE),
						     covered(in_note, i % ART_EDGE, i / ART_EDGE)));
	round_corners((uint8_t *)(colors + ART_EDGE * ART_EDGE));
	return 0;
}

void art_free(struct art *art)
{
	osal_free(art->cover.unaligned_data);
	osal_free(art->ground.unaligned_data);
	memset(art, 0, sizeof(*art));
}
