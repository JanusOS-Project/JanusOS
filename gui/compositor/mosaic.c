// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Draw all the pictures of a scene in one pass, a band at a time in fast memory if there is any,
 * and in the same way a picture that is worked out row by row.
 *
 * What the CPU draws into a frame buffer in external memory is read into the cache and written
 * back, for the ground and again for every picture over it. From a band each pixel goes there once,
 * copied by a device while the next band is composed.
 */
#include "compositor/sample.h"
#include "trace/ui.h"
#include "src/draw/lv_draw_private.h"
#include "src/misc/lv_area_private.h"
#include <string.h>

static struct mosaic mosaic;
static bool in_use;
static const struct gui_bands *bands;

/* The rows of a scene drawn at once without other memory, about as many as fit into that */
#define STRIP 32
/* Pictures that are worked out and wait to be drawn. A page has one or two */
#define WAITING 4
static struct rows {
	gui_rows_fn paint;
	void *user;
} waiting[WAITING];

void gui_scene_bands(const struct gui_bands *with)
{
	bands = with;
}

struct mosaic *mosaic_begin(const lv_layer_t *layer)
{
	if (in_use || layer->color_format != LV_COLOR_FORMAT_RGB565 || layer->opa != LV_OPA_COVER)
		return NULL;
	mosaic.tile_count = mosaic.run_count = 0;
	return &mosaic;
}

/* A fill of the ground's color to LVGL, which orders it among the other tasks of the layer */
void mosaic_draw(lv_layer_t *layer)
{
	lv_draw_fill_dsc_t fill;

	lv_draw_fill_dsc_init(&fill);
	fill.color = mosaic.ground;
	fill.base.user_data = &mosaic;
	in_use = true;
	lv_draw_fill(layer, &fill, &layer->_clip_area);
}

bool gui_rows_draw(lv_layer_t *layer, const lv_area_t *area, gui_rows_fn paint, void *user)
{
	struct rows *r = waiting;
	lv_draw_fill_dsc_t fill;
	lv_area_t clipped;

	if (layer->color_format != LV_COLOR_FORMAT_RGB565 || layer->opa != LV_OPA_COVER)
		return false;
	if (!lv_area_intersect(&clipped, area, &layer->_clip_area))
		return true;
	while (r->paint)
		if (++r == waiting + WAITING)
			return false;
	*r = (struct rows){ paint, user };
	lv_draw_fill_dsc_init(&fill);
	fill.base.user_data = r;
	lv_draw_fill(layer, &fill, &clipped);
	return true;
}

/* What a task of ours draws: one of the waiting pictures, or NULL if it is the mosaic */
static struct rows *rows_of(const lv_draw_task_t *task)
{
	void *user = ((const lv_draw_dsc_base_t *)task->draw_dsc)->user_data;

	for (unsigned i = 0; i < WAITING; i++)
		if (user == &waiting[i])
			return &waiting[i];
	return NULL;
}

bool mosaic_task(const lv_draw_task_t *task)
{
	const lv_draw_dsc_base_t *base = task->draw_dsc;

	return task->type == LV_DRAW_TASK_TYPE_FILL &&
	       (base->user_data == &mosaic || rows_of(task));
}

static void fill(const struct pixels *to, uint16_t color)
{
	int w = lv_area_get_width(&to->area), h = lv_area_get_height(&to->area);
	uint32_t two = (uint32_t)color << 16 | color;

	for (int y = 0; y < h; y++) {
		uint16_t *out = (uint16_t *)(to->base + y * to->pitch);
		int left = w;

		if ((uintptr_t)out & 2U) {
			*out++ = color;
			left--;
		}
		/* A constant size permits word stores without aliasing the row */
		for (; left >= 8; left -= 8, out += 8) {
			memcpy(out, &two, sizeof(two));
			memcpy(out + 2, &two, sizeof(two));
			memcpy(out + 4, &two, sizeof(two));
			memcpy(out + 6, &two, sizeof(two));
		}
		while (left-- > 0)
			*out++ = color;
	}
}

/* A band, and how much of its light the copy is to leave: all, or less if a device darkens it */
struct band {
	struct pixels px;
	unsigned light;
};

/* Whether a picture is on every pixel, however little of it shows */
static bool fills(const struct gui_tile *tile, const lv_area_t *clip, const lv_area_t *area)
{
	struct gui_transform at = tile->to;

	at.opacity = LV_OPA_COVER;
	return lv_area_is_in(area, clip, 0) && gui_transform_covers(&at, area);
}

/* Draw the pictures of a band. It begins with the last one that is on all of it, in full or over a
 * black ground: what is below that is hidden, and is not drawn. Return how much of the band's light
 * is still to be left: if a device can see to that, one picture alone is drawn as it is */
static unsigned compose(const struct pixels *to, bool device)
{
	const uint16_t ground = lv_color_to_u16(mosaic.ground);
	const struct gui_tile *tile = mosaic.tiles, *first = NULL;
	unsigned light = SAMPLE_ALL, count = 0;

	for (unsigned i = 0; i < mosaic.run_count; i++) {
		const lv_area_t *clip = &mosaic.runs[i].clip;

		for (unsigned n = mosaic.runs[i].count; n; n--, tile++) {
			unsigned shows = SAMPLE_OF(tile->to.opacity);
			lv_area_t seen;

			if (!shows || !lv_area_intersect(&seen, clip, &to->area) ||
			    !lv_area_intersect(&seen, &seen, &tile->to.bounds))
				continue;
			count++;
			if (!fills(tile, clip, &to->area) ||
			    (shows != SAMPLE_ALL && (ground || count > 1)))
				continue;
			first = tile;
			light = shows;
			count = 1;
		}
	}
	if (!first)
		fill(to, ground);
	device = device && count == 1;
	tile = mosaic.tiles;
	for (unsigned i = 0; i < mosaic.run_count; i++) {
		for (unsigned n = mosaic.runs[i].count; n; n--, tile++) {
			struct gui_tile it = *tile;

			if (first && tile < first)
				continue;
			if (tile == first && device)
				it.to.opacity = LV_OPA_COVER;
			sample_paint(to, &it, &mosaic.runs[i].clip, tile == first);
		}
	}
	return device ? light : SAMPLE_ALL;
}

/* Draw the pixels of a picture that is worked out, or the mosaic's if rows is NULL, and return how
 * much of their light a device is to leave */
static unsigned draw(const struct pixels *to, const struct rows *rows, bool device)
{
	uint32_t start = ui_trace_begin();
	unsigned light = SAMPLE_ALL;

	if (rows)
		rows->paint(rows->user, (uint16_t *)to->base, to->pitch / 2, &to->area);
	else
		light = compose(to, device);
	ui_trace_end(UI_CPU_SCALE, start, lv_area_get_size(&to->area));
	return light;
}

static void copy(const struct pixels *to, const struct band *band)
{
	const struct pixels *from = &band->px;
	int w = lv_area_get_width(&from->area), h = lv_area_get_height(&from->area);

	for (int y = 0; y < h; y++) {
		uint8_t *out = to->base + (from->area.y1 - to->area.y1 + y) * to->pitch;
		const uint8_t *in = from->base + y * from->pitch;

		if (band->light == SAMPLE_ALL)
			lv_memcpy(out, in, w * 2);
		else
			sample_dim((uint16_t *)out, (const uint16_t *)in, w, band->light);
	}
}

/* Have a device copy a band, zero if it has begun to */
static int send(const struct pixels *to, const struct band *band)
{
	const struct pixels *from = &band->px;
	uint16_t *out = (uint16_t *)(to->base + (from->area.y1 - to->area.y1) * to->pitch);
	const uint16_t *in = (const uint16_t *)from->base;
	unsigned w = lv_area_get_width(&from->area), h = lv_area_get_height(&from->area);

	if (band->light == SAMPLE_ALL)
		return bands->copy(out, to->pitch / 2, in, from->pitch / 2, w, h);
	return bands->dim(out, to->pitch / 2, in, from->pitch / 2, w, h, band->light);
}

/* Draw one band while the one before is copied. A band stays as it is until its copy is known to
 * have succeeded, and is copied by the CPU otherwise. */
static void in_bands(const struct pixels *to, const struct rows *what, uint8_t *memory, size_t half,
		     uint32_t pitch)
{
	struct band band[2];
	const struct band *sent = NULL;
	int rows = half / pitch;
	unsigned turn = 0;

	for (int y = to->area.y1; y <= to->area.y2; y += rows, turn ^= 1) {
		struct band *now = &band[turn];

		now->px = (struct pixels){ memory + turn * half, pitch, to->area };
		now->px.area.y1 = y;
		now->px.area.y2 = LV_MIN(to->area.y2, y + rows - 1);
		now->light = draw(&now->px, what, bands->dim != NULL);
		if (sent && bands->wait())
			copy(to, sent);
		sent = now;
		if (send(to, now)) {
			copy(to, now);
			sent = NULL;
		}
	}
	if (sent && bands->wait())
		copy(to, sent);
}

/* Draw into the layer itself. The pictures of a scene go a few rows at a time there, too, for what
 * one hides of another */
static void in_place(const struct pixels *to, const struct rows *what)
{
	int rows = what ? lv_area_get_height(&to->area) : STRIP;
	struct pixels part = *to;

	for (int y = to->area.y1; y <= to->area.y2; y += rows, part.base += rows * to->pitch) {
		part.area.y1 = y;
		part.area.y2 = LV_MIN(to->area.y2, y + rows - 1);
		(void)draw(&part, what, false);
	}
}

void mosaic_paint(lv_layer_t *layer, lv_draw_task_t *task)
{
	struct pixels to = { .pitch = layer->draw_buf->header.stride };
	struct rows *what = rows_of(task);
	uint8_t *memory = NULL;
	size_t size = 0;
	uint32_t pitch;

	if (!what)
		in_use = false;
	if (!lv_area_intersect(&to.area, &task->area, &task->clip_area) ||
	    !lv_area_intersect(&to.area, &to.area, &layer->buf_area)) {
		if (what)
			what->paint = NULL;
		return;
	}
	to.base = lv_draw_buf_goto_xy(layer->draw_buf, to.area.x1 - layer->buf_area.x1,
				      to.area.y1 - layer->buf_area.y1);
	/* Whole words a row, for the pairs of pixels both of them write */
	pitch = LV_ALIGN_UP(lv_area_get_width(&to.area) * 2, 4);
	if (bands)
		memory = bands->open(layer->draw_buf, &size);
	if (memory && size / 2 >= pitch)
		in_bands(&to, what, memory, size / 2 & ~(size_t)3, pitch);
	else
		in_place(&to, what);
	if (what)
		what->paint = NULL;
}
