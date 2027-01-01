// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Choose and schedule accelerated LVGL tasks on the GUI thread.
 */
#include "screen/epic.h"
#include "selection.h"
#include "transfer.h"
#include "trace/ui.h"
#include "lvgl.h"
#include "src/draw/lv_draw_private.h"
#include "src/draw/sw/lv_draw_sw.h"
#include "src/misc/lv_area_private.h"

#include <errno.h>

#define EPIC_ID 71

struct transfer {
	lv_draw_task_t *task;
	struct draw_band band;
	lv_area_t area;
};

/* Only the GUI thread changes tasks. The ISR knows nothing about LVGL. */
struct draw_unit {
	lv_draw_unit_t base;
	struct transfer active;
};

static enum epic_policy policy = CONFIG_JANUS_EPIC_POLICY;
static struct draw_unit *accelerator;
/* The copy of a composed band under way */
static struct draw_band composed;

void epic_draw_policy(enum epic_policy mode)
{
	lv_draw_wait_for_finish();
	policy = mode;
}

static bool image_source(lv_draw_task_t *t, struct blit_job *j, const lv_area_t *a)
{
	const lv_draw_image_dsc_t *d = t->draw_dsc;
	lv_image_header_t h;
	unsigned size, bpp;
	int32_t x = t->area.x1 - a->x1, y = t->area.y1 - a->y1;

	/* The hardware sampler interpolates. A caller asking for nearest
	 * neighbours must keep that contract under every policy. */
	if (!d->antialias && (d->scale_x != 256 || d->scale_y != 256 || d->rotation))
		return false;
	if (!d->src || d->tile || d->skew_x || d->skew_y || d->clip_radius || d->bitmap_mask_src ||
	    d->colorkey || d->blend_mode != LV_BLEND_MODE_NORMAL || d->scale_x < 25 ||
	    d->scale_y < 25 || d->scale_x > 1024 || d->scale_y > 1024 || d->pivot.x < -1023 ||
	    d->pivot.y < -1023 || d->pivot.x > 1023 || d->pivot.y > 1023 || x < -1023 || x > 1023 ||
	    y < -1023 || y > 1023 || (d->rotation && d->scale_x != d->scale_y))
		return false;
	if (t->type == LV_DRAW_TASK_TYPE_LAYER) {
		const lv_layer_t *src = d->src;
		const lv_draw_buf_t *buf = src->draw_buf;
		if (!buf)
			return false;
		j->src = buf->data;
		size = buf->data_size;
		h = buf->header;
	} else {
		const lv_image_dsc_t *img = d->src;
		if (lv_image_src_get_type(img) != LV_IMAGE_SRC_VARIABLE)
			return false;
		j->src = img->data;
		size = img->data_size;
		h = img->header;
	}
	if (!j->src ||
	    h.flags & (LV_IMAGE_FLAGS_PREMULTIPLIED | LV_IMAGE_FLAGS_COMPRESSED |
		       LV_IMAGE_FLAGS_CUSTOM_DRAW) ||
	    !h.w || !h.h || h.w > 1024 || h.h > 1024 || h.w != lv_area_get_width(&t->area) ||
	    h.h != lv_area_get_height(&t->area) ||
	    (h.cf != LV_COLOR_FORMAT_A8 && d->recolor_opa > LV_OPA_MIN))
		return false;
	switch (h.cf) {
	case LV_COLOR_FORMAT_RGB565:
		j->format = BLIT_FMT_RGB565;
		bpp = 2;
		break;
	case LV_COLOR_FORMAT_ARGB8888:
		j->format = BLIT_FMT_ARGB8888;
		bpp = 4;
		break;
	case LV_COLOR_FORMAT_A8:
		j->format = BLIT_FMT_A8;
		bpp = 1;
		j->color = lv_color_to_u16(d->recolor);
		break;
	default:
		return false;
	}
	if (h.stride < h.w * bpp || h.stride % bpp || size < h.stride * h.h)
		return false;
	j->alpha = d->opa;
	j->src_stride = h.stride / bpp;
	j->src_w = h.w;
	j->src_h = h.h;
	j->scale_x = d->scale_x;
	j->scale_y = d->scale_y;
	j->angle = d->rotation % 3600;
	j->x = x;
	j->y = y;
	j->pivot_x = d->pivot.x;
	j->pivot_y = d->pivot.y;
	return true;
}

/* A buffer can still be absent during evaluation. Recheck the actual
 * allocation at dispatch. Padding belongs to the task only on a full write. */
static bool whole_lines(const lv_layer_t *layer, const lv_area_t *area, unsigned pitch)
{
	const lv_draw_buf_t *buf = layer->draw_buf;
	unsigned size = lv_area_get_size(area) * 2U;
	unsigned offset = (area->y1 - layer->buf_area.y1) * pitch + area->x1 - layer->buf_area.x1;
	uintptr_t address = (buf ? (uintptr_t)buf->data : 0) + offset * 2U;

	return pitch == (unsigned)lv_area_get_width(area) &&
	       IS_ALIGNED(address, CONFIG_DCACHE_LINE_SIZE) &&
	       (IS_ALIGNED(size, CONFIG_DCACHE_LINE_SIZE) ||
		(buf && lv_area_is_equal(area, &layer->buf_area) &&
		 buf->data_size >= ROUND_UP(size, CONFIG_DCACHE_LINE_SIZE)));
}

static bool plan(lv_draw_task_t *t, struct transfer *p)
{
	lv_layer_t *layer = t->target_layer;
	struct blit_job *j = &p->band.job;
	lv_area_t *a = &p->area;
	unsigned pitch;

	if (policy == EPIC_SOFTWARE || t->opa != LV_OPA_COVER ||
	    layer->color_format != LV_COLOR_FORMAT_RGB565 ||
	    !lv_area_intersect(a, &t->_real_area, &t->clip_area) ||
	    !lv_area_intersect(a, a, &layer->buf_area) || lv_area_get_width(a) > 1024 ||
	    lv_area_get_height(a) > 1024)
		return false;
	if (t->type == LV_DRAW_TASK_TYPE_FILL) {
		const lv_draw_fill_dsc_t *d = t->draw_dsc;
		if (d->radius || d->grad.dir != LV_GRAD_DIR_NONE)
			return false;
		j->color = lv_color_to_u16(d->color);
		j->alpha = d->opa;
	} else if ((t->type != LV_DRAW_TASK_TYPE_IMAGE && t->type != LV_DRAW_TASK_TYPE_LAYER) ||
		   !image_source(t, j, a)) {
		return false;
	}
	j->w = lv_area_get_width(a);
	j->h = lv_area_get_height(a);
	p->task = t;
	pitch = layer->draw_buf ? layer->draw_buf->header.stride / 2 :
				  lv_area_get_width(&layer->buf_area);
	p->band.direct = opaque(j) && whole_lines(layer, a, pitch);
	if (policy == EPIC_AUTO && !worthwhile(j, pitch, p->band.direct)) {
#ifdef CONFIG_JANUS_GUI_PROFILE
		ui_trace_record(UI_EPIC_SKIP, 0, j->w * j->h);
#endif
		return false;
	}
	return true;
}

static int32_t evaluate(lv_draw_unit_t *unit, lv_draw_task_t *t)
{
	struct transfer p = { 0 };
	LV_UNUSED(unit);
	if (t->preference_score <= 80 || !plan(t, &p))
		return 0;
	t->preference_score = 80;
	t->preferred_draw_unit_id = EPIC_ID;
	return 1;
}

static void fallback(struct transfer *p)
{
	lv_draw_task_t *t = p->task;
	lv_area_t save = t->clip_area;

	/* Already committed stripes must not be blended again. */
	t->clip_area = p->area;
	if (t->type == LV_DRAW_TASK_TYPE_FILL)
		lv_draw_sw_fill(t, t->draw_dsc, &t->area);
	else if (t->type == LV_DRAW_TASK_TYPE_LAYER)
		lv_draw_sw_layer(t, t->draw_dsc, &t->area);
	else
		lv_draw_sw_image(t, t->draw_dsc, &t->area);
	t->clip_area = save;
}

static void finish(struct transfer *p, int rc)
{
	if (rc) {
		uint32_t stamp = ui_trace_begin();
		fallback(p);
		ui_trace_end(UI_EPIC_RETRY, stamp, lv_area_get_size(&p->area));
	}
	p->task->state = LV_DRAW_TASK_STATE_FINISHED;
	p->task = NULL;
	lv_draw_dispatch_request();
}

static void collect(struct transfer *p, bool wait)
{
	struct blit_job *j = &p->band.job;

	while (p->task) {
		int rc = draw_band_collect(&p->band, wait);

		if (rc == -EAGAIN)
			return;
		if (rc || p->band.rows == j->h) {
			finish(p, rc);
			return;
		}
		j->h -= p->band.rows;
		j->dst += j->stride * p->band.rows;
		if (j->src)
			j->y -= p->band.rows;
		p->area.y1 += p->band.rows;
		rc = draw_band_start(&p->band);
		if (rc)
			finish(p, rc);
		if (!wait)
			return;
	}
}

static int32_t drain(lv_draw_unit_t *unit)
{
	collect(&((struct draw_unit *)unit)->active, true);
	return 0;
}

/* At a fractional reduction the engine rounds the last sample toward
 * the interior. LVGL can cover one extra row and column. Render those
 * edges once, outside the region reserved for asynchronous writeback. */
static void edges(struct transfer *p)
{
	struct blit_job *j = &p->band.job;
	const lv_area_t *bounds = &p->task->_real_area;
	lv_area_t core = *bounds;
	lv_area_t strips[4], inside;
	int count;
	if (!j->src || j->angle || (j->scale_x >= 256 && j->scale_y >= 256) ||
	    (j->scale_x % 64 == 0 && j->scale_y % 64 == 0))
		return;
	core.x1 += 2;
	core.y1 += 2;
	core.x2 -= 2;
	core.y2 -= 2;
	if (core.x1 > core.x2 || core.y1 > core.y2 ||
	    !lv_area_intersect(&inside, &core, &p->area)) {
		fallback(p);
		finish(p, 0);
		return;
	}
	j->x -= inside.x1 - p->area.x1;
	j->y -= inside.y1 - p->area.y1;
	j->w = lv_area_get_width(&inside);
	j->h = lv_area_get_height(&inside);
	count = lv_area_diff(strips, &p->area, &inside);
	for (int i = 0; i < count; i++) {
		p->area = strips[i];
		fallback(p);
	}
	p->area = inside;
}

static int32_t dispatch(lv_draw_unit_t *unit, lv_layer_t *layer)
{
	struct transfer *p = &((struct draw_unit *)unit)->active;
	lv_draw_task_t *t;
	int rc;

	collect(p, false);
	if (p->task)
		return LV_DRAW_UNIT_IDLE;
	t = lv_draw_get_next_available_task(layer, NULL, EPIC_ID);
	if (!t || t->preferred_draw_unit_id != EPIC_ID || !lv_draw_layer_alloc_buf(layer))
		return LV_DRAW_UNIT_IDLE;
	t->state = LV_DRAW_TASK_STATE_IN_PROGRESS;
	t->draw_unit = unit;
	*p = (struct transfer){ .task = t, .area = t->clip_area };
	if (!plan(t, p)) {
		p->area = t->clip_area;
		finish(p, -EINVAL);
		return 1;
	}
	edges(p);
	if (!p->task)
		return 1;
	p->band.job.dst = lv_draw_buf_goto_xy(layer->draw_buf, p->area.x1 - layer->buf_area.x1,
					      p->area.y1 - layer->buf_area.y1);
	p->band.job.stride = layer->draw_buf->header.stride / 2;
	rc = draw_band_start(&p->band);
	if (rc)
		finish(p, rc);
	else
		lv_draw_dispatch_request();
	return 1;
}

void *epic_bands_open(const lv_draw_buf_t *to, size_t *size)
{
	if (!accelerator || policy == EPIC_SOFTWARE ||
	    !IS_ALIGNED(to->data, CONFIG_DCACHE_LINE_SIZE) ||
	    to->data_size < ROUND_UP(to->header.stride * to->header.h, CONFIG_DCACHE_LINE_SIZE))
		return NULL;
	collect(&accelerator->active, true);
	return draw_band_memory(size);
}

static int send(uint16_t *to, unsigned to_stride, const uint16_t *from, unsigned from_stride,
		unsigned width, unsigned height, uint8_t alpha)
{
	composed = (struct draw_band){
		.job = { .dst = to,
			 .stride = to_stride,
			 .src = from,
			 .src_stride = from_stride,
			 .w = width,
			 .h = height,
			 .src_w = width,
			 .src_h = height,
			 .format = BLIT_FMT_RGB565,
			 .alpha = alpha,
			 .plain = alpha != 255,
			 .scale_x = 256,
			 .scale_y = 256 },
		.direct = true,
	};
	return draw_band_start(&composed);
}

int epic_band_copy(uint16_t *to, unsigned to_stride, const uint16_t *from, unsigned from_stride,
		   unsigned width, unsigned height)
{
	return send(to, to_stride, from, from_stride, width, height, 255);
}

int epic_band_dim(uint16_t *to, unsigned to_stride, const uint16_t *from, unsigned from_stride,
		  unsigned width, unsigned height, unsigned light)
{
	/* The engine multiplies by 256ths */
	return light < 32 ? send(to, to_stride, from, from_stride, width, height, light * 8) :
			    -EINVAL;
}

int epic_band_wait(void)
{
	int rc = draw_band_collect(&composed, true);

	return rc || composed.rows == composed.job.h ? rc : -EIO;
}

void epic_draw_init(void)
{
	lv_draw_unit_t *u;

	if (!draw_band_ready())
		return;
	u = lv_draw_create_unit(sizeof(struct draw_unit));
	if (!u)
		return;
	accelerator = (struct draw_unit *)u;
	u->name = "EPIC";
	u->evaluate_cb = evaluate;
	u->dispatch_cb = dispatch;
	u->wait_for_finish_cb = drain;
}
