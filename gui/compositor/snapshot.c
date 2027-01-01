// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Draw opaque RGB565 surfaces with exact sample positions and rounded clips.
 */
#include "compositor/sample.h"
#include <string.h>
#include "trace/ui.h"
#include "core/core.h"
#include "src/draw/lv_draw_private.h"
#include "src/misc/lv_area_private.h"

/* The private tag limits this unit to our own opaque, uncompressed RGB565
 * snapshots. Keep LVGL's task ordering, clipping and software fallback. */
#define SNAPSHOT_ID 72
static char tag, disc;

static int32_t evaluate(lv_draw_unit_t *unit, lv_draw_task_t *task)
{
	const lv_draw_image_dsc_t *d = task->draw_dsc;
	LV_UNUSED(unit);
	if (mosaic_task(task)) {
		task->preferred_draw_unit_id = SNAPSHOT_ID;
		task->preference_score = 70;
		return 1;
	}
	if (task->type != LV_DRAW_TASK_TYPE_IMAGE ||
	    (d->base.user_data != &tag && d->base.user_data != &disc) ||
	    task->target_layer->color_format != LV_COLOR_FORMAT_RGB565 ||
	    task->opa != LV_OPA_COVER || d->header.cf != LV_COLOR_FORMAT_RGB565 || d->rotation ||
	    task->preference_score <= 70)
		return 0;
	/* LVGL works out the area of a scaled picture from its first and last sample, which leaves
	 * out up to a sample's size at its far edges. A task that only those meet would count as
	 * independent of this one, and either could be drawn first. */
	task->_real_area = (lv_area_t){ task->area.x1, task->area.y1,
					task->area.x1 + (int32_t)d->base.id1 - 1,
					task->area.y1 + (int32_t)d->base.id2 - 1 };
	task->preferred_draw_unit_id = SNAPSHOT_ID;
	/* Use identical pixel centers throughout a fade. The generic
	 * transform rounds the destination edges differently. */
	task->preference_score = 70;
	return 1;
}

static int inset(int row, int h, int r)
{
	int y = LV_MIN(row, h - 1 - row);
	int dy = r - y - 1;
	if (y >= r)
		return 0;
	return r - (int)lv_sqrt32((uint32_t)r * r - (uint32_t)dy * dy);
}

static uint16_t blend(uint16_t fg, uint16_t bg, unsigned weight)
{
	const uint32_t mask = 0x07e0f81f;
	uint32_t a = (((uint32_t)fg << 16u) | (uint32_t)fg) & mask;
	uint32_t b = (((uint32_t)bg << 16u) | (uint32_t)bg) & mask;
	uint32_t color = (b + (((a - b) * weight) >> 5)) & mask;
	return color | (color >> 16);
}

static int margin(const struct gui_transform *t, int row, int h, int w)
{
	int dy, r, span;
	if (!t->circular || t->radius <= 0)
		return inset(row, h, LV_CLAMP(0, t->radius, LV_MIN(w, h) / 2));
	dy = LV_ABS(2 * row + 1 - h);
	r = t->radius * 2;
	if (dy >= r)
		return w;
	span = lv_sqrt32((uint32_t)r * r - (uint32_t)dy * dy);
	return LV_MAX(0, (w - span) / 2);
}

/* Use exact source centers for both axes. Rounding the scale to 16.16
 * before stepping can select the preceding pixel at a half-way tie.
 * With extents <= 65535 and offset < dest the numerator fits in 32 bits. */
static unsigned center(unsigned offset, unsigned source, unsigned dest)
{
	return (offset * source + source / 2) / dest;
}

/* Keep pairs in registers even in size-optimized builds. memcpy of a
 * constant four bytes permits a word store without aliasing a pixel row. */
static uint32_t pair(uint16_t left, uint16_t right)
{
#if LV_BIG_ENDIAN_SYSTEM
	return ((uint32_t)left << 16) | right;
#else
	return ((uint32_t)right << 16) | left;
#endif
}

static void sample_row(uint16_t *out, const uint16_t *in, const uint16_t *index, int count)
{
	if ((uintptr_t)out & 2U) {
		*out++ = in[*index++];
		count--;
	}
	while (count >= 4) {
		uint32_t first = pair(in[index[0]], in[index[1]]);
		uint32_t second = pair(in[index[2]], in[index[3]]);

		memcpy(out, &first, sizeof(first));
		memcpy(out + 2, &second, sizeof(second));
		out += 4;
		index += 4;
		count -= 4;
	}
	while (count--)
		*out++ = in[*index++];
}

/* A row as it is, a word at a time wherever it starts. A picture that slides is at an odd pixel in
 * every other place, where lv_memcpy() goes byte by byte and a frame takes longer than a scan */
static void copy_row(uint16_t *out, const uint16_t *in, int count)
{
	if (count > 0 && ((uintptr_t)out & 2U)) {
		*out++ = *in++;
		count--;
	}
	for (; count >= 8; count -= 8, in += 8, out += 8) {
		uint32_t w[4];

		memcpy(&w[0], in, sizeof(w[0]));
		memcpy(&w[1], in + 2, sizeof(w[1]));
		memcpy(&w[2], in + 4, sizeof(w[2]));
		memcpy(&w[3], in + 6, sizeof(w[3]));
		memcpy(out, &w[0], sizeof(w[0]));
		memcpy(out + 2, &w[1], sizeof(w[1]));
		memcpy(out + 4, &w[2], sizeof(w[2]));
		memcpy(out + 6, &w[3], sizeof(w[3]));
	}
	while (count-- > 0)
		*out++ = *in++;
}

/* Two pixels at once: the fields of both that leave room above them, then the others */
static uint32_t dim_pair(uint32_t two, unsigned light)
{
	const uint32_t some = 0x07e0f81f, others = ~some;

	return ((((two & some) * light) >> 5) & some) |
	       ((((two >> 5) & (others >> 5)) * light) & others);
}

void sample_dim(uint16_t *out, const uint16_t *in, int count, unsigned light)
{
	if (count > 0 && ((uintptr_t)out & 2U)) {
		*out++ = blend(*in++, 0, light);
		count--;
	}
	for (; count >= 8; count -= 8, in += 8, out += 8) {
		uint32_t w[4];

		memcpy(&w[0], in, sizeof(w[0]));
		memcpy(&w[1], in + 2, sizeof(w[1]));
		memcpy(&w[2], in + 4, sizeof(w[2]));
		memcpy(&w[3], in + 6, sizeof(w[3]));
		w[0] = dim_pair(w[0], light);
		w[1] = dim_pair(w[1], light);
		w[2] = dim_pair(w[2], light);
		w[3] = dim_pair(w[3], light);
		memcpy(out, &w[0], sizeof(w[0]));
		memcpy(out + 2, &w[1], sizeof(w[1]));
		memcpy(out + 4, &w[2], sizeof(w[2]));
		memcpy(out + 6, &w[3], sizeof(w[3]));
	}
	while (count-- > 0)
		*out++ = blend(*in++, 0, light);
}

bool sample_able(const struct gui_tile *tile)
{
	const lv_draw_buf_t *src = tile->src;
	int32_t w = lv_area_get_width(&tile->to.bounds), h = lv_area_get_height(&tile->to.bounds);

	return src && src->header.cf == LV_COLOR_FORMAT_RGB565 && src->header.w && src->header.h &&
	       !tile->to.angle && w > 0 && h > 0 && w <= 65535 && h <= 65535;
}

/* Drawing is synchronous on the GUI thread. Reuse one column map
 * across rows, including sub-rectangles reached by partial refreshes.
 * Split wider targets into strips so the scratch space stays bounded. */
void sample_paint(const struct pixels *to, const struct gui_tile *tile, const lv_area_t *clip,
		  bool on_black)
{
	enum {
		COLUMNS = 512
	};
	static uint16_t column[COLUMNS];
	const struct gui_transform *t = &tile->to;
	const lv_draw_buf_t *src = tile->src;
	int x = t->bounds.x1, y = t->bounds.y1;
	int w = lv_area_get_width(&t->bounds), h = lv_area_get_height(&t->bounds);
	lv_area_t a;
	unsigned weight = SAMPLE_OF(t->opacity);
	bool copy = src->header.w == w && (weight == SAMPLE_ALL || on_black);
	uint8_t *base;

	if (!weight || !lv_area_intersect(&a, &t->bounds, clip) ||
	    !lv_area_intersect(&a, &a, &to->area))
		return;
	base = to->base + (a.y1 - to->area.y1) * to->pitch + (a.x1 - to->area.x1) * 2;
	for (int first = a.x1; first <= a.x2;) {
		int last = copy ? a.x2 : LV_MIN(a.x2, first + COLUMNS - 1);

		if (!copy) {
			for (int i = first; i <= last; i++)
				column[i - first] = center(i - x, src->header.w, w);
		}
		for (int row = a.y1; row <= a.y2; row++) {
			int skip = margin(t, row - y, h, w);
			int left = LV_MAX(x + skip, first);
			int right = LV_MIN(x + w - 1 - skip, last);
			unsigned sy;
			const uint16_t *in, *index;
			uint16_t *out;
			int count;

			if (left > right)
				continue;
			sy = center(row - y, src->header.h, h);
			in = (const uint16_t *)(src->data + sy * src->header.stride);
			out = (uint16_t *)(base + (row - a.y1) * to->pitch) + (left - a.x1);
			count = right - left + 1;
			if (copy && weight == SAMPLE_ALL) {
				copy_row(out, in + (left - x), count);
				continue;
			}
			if (copy) {
				sample_dim(out, in + (left - x), count, weight);
				continue;
			}
			index = column + (left - first);
			if (weight == SAMPLE_ALL) {
				sample_row(out, in, index, count);
				continue;
			}
			for (int i = 0; i < count; i++)
				out[i] = blend(in[index[i]], on_black ? 0 : out[i], weight);
		}
		first = last + 1;
	}
}

static void paint(lv_layer_t *layer, lv_draw_task_t *task)
{
	const lv_draw_image_dsc_t *d = task->draw_dsc;
	int x = task->area.x1, y = task->area.y1;
	struct gui_tile tile = {
		.src = d->src,
		.to = { .bounds = { x, y, x + (int)d->base.id1 - 1, y + (int)d->base.id2 - 1 },
			.radius = d->clip_radius,
			.circular = d->base.user_data == &disc,
			.opacity = d->opa },
	};
	struct pixels to = { layer->draw_buf->data, layer->draw_buf->header.stride,
			     layer->buf_area };

	sample_paint(&to, &tile, &task->clip_area, false);
}

static int32_t dispatch(lv_draw_unit_t *unit, lv_layer_t *layer)
{
	lv_draw_task_t *t = lv_draw_get_next_available_task(layer, NULL, SNAPSHOT_ID);
	uint32_t start;
	LV_UNUSED(unit);
	if (!t || t->preferred_draw_unit_id != SNAPSHOT_ID || !lv_draw_layer_alloc_buf(layer))
		return LV_DRAW_UNIT_IDLE;
	t->state = LV_DRAW_TASK_STATE_IN_PROGRESS;
	if (mosaic_task(t)) {
		mosaic_paint(layer, t);
	} else {
		start = ui_trace_begin();
		paint(layer, t);
		ui_trace_end(UI_CPU_SCALE, start, lv_area_get_size(&t->_real_area));
	}
	t->state = LV_DRAW_TASK_STATE_FINISHED;
	lv_draw_dispatch_request();
	return 1;
}

void snapshot_init(void)
{
	lv_draw_unit_t *u = lv_draw_create_unit(sizeof(*u));
	if (!u)
		return;
	u->name = "Snapshot";
	u->evaluate_cb = evaluate;
	u->dispatch_cb = dispatch;
}

void gui_snapshot_draw(lv_layer_t *layer, const lv_draw_buf_t *src, const struct gui_transform *to)
{
	lv_draw_image_dsc_t d;
	int32_t w = lv_area_get_width(&to->bounds), h = lv_area_get_height(&to->bounds);
	lv_area_t a = to->bounds;
	if (!src || w <= 0 || h <= 0 || w > 65535 || h > 65535 || !src->header.w ||
	    !src->header.h || !to->opacity)
		return;
	lv_draw_image_dsc_init(&d);
	d.src = src;
	d.opa = to->opacity;
	d.rotation = to->angle;
	d.base.id1 = w;
	d.base.id2 = h;
	d.clip_radius = LV_CLAMP(0, to->radius, LV_MIN(w, h) / 2);
	d.scale_x = LV_MAX(1, (w * 256 + src->header.w - 1) / src->header.w);
	d.scale_y = LV_MAX(1, (h * 256 + src->header.h - 1) / src->header.h);
	if (to->angle) {
		d.pivot = (lv_point_t){ src->header.w / 2, src->header.h / 2 };
		a.x1 += w / 2 - d.pivot.x;
		a.y1 += h / 2 - d.pivot.y;
	} else if (to->circular && to->radius > 0) {
		d.clip_radius = to->radius;
		d.base.user_data = &disc;
		d.antialias = false;
	} else if (d.clip_radius || w != src->header.w || h != src->header.h) {
		/* A one-pixel reduction can still round to 256 in LVGL. */
		d.base.user_data = &tag;
		d.antialias = false;
	}
	a.x2 = a.x1 + src->header.w - 1;
	a.y2 = a.y1 + src->header.h - 1;
	lv_draw_image(layer, &d, &a);
}
