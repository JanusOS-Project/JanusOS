// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Draw all the pictures of a scene in one pass, a band at a time in fast memory if there is any.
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

bool mosaic_task(const lv_draw_task_t *task)
{
	const lv_draw_dsc_base_t *base = task->draw_dsc;

	return task->type == LV_DRAW_TASK_TYPE_FILL && base->user_data == &mosaic;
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

static void compose(const struct pixels *to)
{
	const struct gui_tile *tile = mosaic.tiles;
	uint32_t start = ui_trace_begin();

	if (!mosaic.covered)
		fill(to, lv_color_to_u16(mosaic.ground));
	for (unsigned i = 0; i < mosaic.run_count; i++)
		for (unsigned n = mosaic.runs[i].count; n; n--)
			sample_paint(to, tile++, &mosaic.runs[i].clip);
	ui_trace_end(UI_CPU_SCALE, start, lv_area_get_size(&to->area));
}

static void copy(const struct pixels *to, const struct pixels *from)
{
	int w = lv_area_get_width(&from->area), h = lv_area_get_height(&from->area);

	for (int y = 0; y < h; y++)
		lv_memcpy(to->base + (from->area.y1 - to->area.y1 + y) * to->pitch,
			  from->base + y * from->pitch, w * 2);
}

/* Compose one band while the one before is copied. A band stays as it is until its copy is known to
 * have succeeded, and is copied by the CPU otherwise. */
static void in_bands(const struct pixels *to, uint8_t *memory, size_t half, uint32_t pitch)
{
	struct pixels band[2];
	const struct pixels *sent = NULL;
	int rows = half / pitch, w = lv_area_get_width(&to->area);
	unsigned turn = 0;

	for (int y = to->area.y1; y <= to->area.y2; y += rows, turn ^= 1) {
		struct pixels *now = &band[turn];

		*now = (struct pixels){ memory + turn * half, pitch, to->area };
		now->area.y1 = y;
		now->area.y2 = LV_MIN(to->area.y2, y + rows - 1);
		compose(now);
		if (sent && bands->wait())
			copy(to, sent);
		sent = now;
		if (bands->copy((uint16_t *)(to->base + (y - to->area.y1) * to->pitch),
				to->pitch / 2, (const uint16_t *)now->base, pitch / 2, w,
				lv_area_get_height(&now->area))) {
			copy(to, now);
			sent = NULL;
		}
	}
	if (sent && bands->wait())
		copy(to, sent);
}

void mosaic_paint(lv_layer_t *layer, lv_draw_task_t *task)
{
	struct pixels to = { .pitch = layer->draw_buf->header.stride };
	uint8_t *memory = NULL;
	size_t size = 0;
	uint32_t pitch;

	in_use = false;
	if (!lv_area_intersect(&to.area, &task->clip_area, &layer->buf_area))
		return;
	to.base = lv_draw_buf_goto_xy(layer->draw_buf, to.area.x1 - layer->buf_area.x1,
				      to.area.y1 - layer->buf_area.y1);
	/* Whole words a row, for the pairs of pixels both of them write */
	pitch = LV_ALIGN_UP(lv_area_get_width(&to.area) * 2, 4);
	if (bands)
		memory = bands->open(layer->draw_buf, &size);
	if (memory && size / 2 >= pitch)
		in_bands(&to, memory, size / 2 & ~(size_t)3, pitch);
	else
		compose(&to);
}
