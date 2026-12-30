// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Shrink glyphs of LVGL's built-in font.
 */
#include "letters.h"

/* The sizes the firmware has, the smallest first */
static const struct built_in {
	int size;
	const lv_font_t *font;
} sizes[] = {
	{ 16, &lv_font_montserrat_16 },
	{ 24, &lv_font_montserrat_24 },
#if LV_FONT_MONTSERRAT_32
	{ 32, &lv_font_montserrat_32 },
#endif
};

/* The others by their size, each filled when first asked for: 32 has no use for its last two */
static lv_font_t shrunk[31];

/* A glyph's pixels, from the middle of its line */
struct box {
	int x, y, w, h;
};

/* a / b rounded down */
static int down(int a, int b)
{
	return a < 0 ? -((b - 1 - a) / b) : a / b;
}

/* Where a centered label has the glyph, in the built-in size */
static struct box whole_box(const lv_font_t *font, const lv_font_fmt_txt_glyph_dsc_t *glyph)
{
	int advance = (glyph->adv_w + 8) / 16;

	return (struct box){
		.x = glyph->ofs_x - (advance + 1) / 2,
		.y = font->line_height - font->line_height / 2 - font->base_line - glyph->box_h -
		     glyph->ofs_y,
		.w = glyph->box_w,
		.h = glyph->box_h,
	};
}

/* All pixels it has a part of once shrunk */
static struct box shrunk_box(struct box b, int size, int full)
{
	int x = down(b.x * size, full), y = down(b.y * size, full);

	return (struct box){
		.x = x,
		.y = y,
		.w = -down(-(b.x + b.w) * size, full) - x,
		.h = -down(-(b.y + b.h) * size, full) - y,
	};
}

static const lv_font_fmt_txt_glyph_dsc_t *built_in_glyph(const lv_font_t *font, uint32_t id)
{
	const lv_font_fmt_txt_dsc_t *dsc = font->dsc;

	return &dsc->glyph_dsc[id];
}

static bool glyph_dsc(const lv_font_t *font, lv_font_glyph_dsc_t *g, uint32_t letter, uint32_t next)
{
	const struct built_in *from = font->user_data;
	struct box b;
	int half;
	(void)next;

	if (!from->font->get_glyph_dsc(from->font, g, letter, 0))
		return false;
	b = shrunk_box(whole_box(from->font, built_in_glyph(from->font, g->gid.index)),
		       font - shrunk, from->size);
	/* An even advance has its middle between two pixels, as the line has */
	half = (g->adv_w * (font - shrunk) / from->size + 1) / 2;
	g->adv_w = 2 * half;
	g->ofs_x = half + b.x;
	g->ofs_y = font->line_height - font->line_height / 2 - font->base_line - b.h - b.y;
	g->box_w = b.w;
	g->box_h = b.h;
	g->format = LV_FONT_GLYPH_FORMAT_A8;
	return true;
}

/* The part of the pixel at that lies from start on, over a length */
static int overlap(int start, int length, int at, int size)
{
	return LV_MIN(start + length, (at + 1) * size) - LV_MAX(start, at * size);
}

/* Each pixel is the mean of what it covers of the built-in glyph. Lengths are in parts of that
 * one's pixels, size to each: a pixel here covers full of them. */
static void shrink(const lv_draw_buf_t *in, struct box from, lv_draw_buf_t *out, struct box to,
		   int size, int full)
{
	for (int y = 0; y < to.h; y++) {
		int top = (to.y + y) * full - from.y * size;
		uint8_t *line = out->data + y * out->header.stride;

		for (int x = 0; x < to.w; x++) {
			int left = (to.x + x) * full - from.x * size;
			unsigned sum = 0;

			for (int v = LV_MAX(0, top / size); v < from.h && v * size < top + full;
			     v++)
				for (int u = LV_MAX(0, left / size);
				     u < from.w && u * size < left + full; u++)
					sum += overlap(top, full, v, size) *
					       overlap(left, full, u, size) *
					       in->data[v * in->header.stride + u];
			line[x] = (sum + full * full / 2) / (full * full);
		}
	}
}

static const void *glyph_bitmap(lv_font_glyph_dsc_t *g, lv_draw_buf_t *out)
{
	const lv_font_t *font = g->resolved_font;
	const struct built_in *from = font->user_data;
	struct box whole = whole_box(from->font, built_in_glyph(from->font, g->gid.index));
	lv_font_glyph_dsc_t source = *g;
	lv_draw_buf_t *in;
	bool found;

	in = lv_draw_buf_create(whole.w, whole.h, LV_COLOR_FORMAT_A8, LV_STRIDE_AUTO);
	if (!in)
		return NULL;
	source.resolved_font = from->font;
	found = from->font->get_glyph_bitmap(&source, in) != NULL;
	if (found) {
		shrink(in, whole, out, shrunk_box(whole, font - shrunk, from->size), font - shrunk,
		       from->size);
		lv_draw_buf_flush_cache(out, NULL);
	}
	lv_draw_buf_destroy(in);
	return found ? out : NULL;
}

const lv_font_t *launcher_letters(int size)
{
	const struct built_in *from = sizes;
	lv_font_t *font;

	while (from < &sizes[sizeof(sizes) / sizeof(sizes[0]) - 1] && from->size < size)
		from++;
	/* A pixel more is hardly larger, and sharp */
	if (size >= from->size - 1)
		return from->font;
	font = &shrunk[LV_MAX(size, 1)];
	if (!font->user_data) {
		size = font - shrunk;
		*font = (lv_font_t){
			.user_data = (void *)from,
			.get_glyph_dsc = glyph_dsc,
			.get_glyph_bitmap = glyph_bitmap,
			.line_height = from->font->line_height * size / from->size,
			.base_line = from->font->base_line * size / from->size,
			.kerning = LV_FONT_KERNING_NONE,
		};
	}
	return font;
}
