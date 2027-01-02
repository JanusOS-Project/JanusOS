// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The compositor's surfaces: captures of objects, counted by their owners and against one limit of
 * memory (CONFIG_JANUS_COMPOSITOR_KB). When that is short the stills of pages at rest are the first
 * to go, then the one offered, and then the picture of a list that scrolls.
 */
#include "compositor/surface.h"
#include "compositor/still.h"
#include "gui/measure.h"
#include "osal/mem.h"
#include "src/core/lv_obj_draw_private.h"
#include "src/core/lv_refr_private.h"
#include "src/display/lv_display_private.h"
#include "src/draw/lv_draw_private.h"

#define SURFACES 12
#define LIMIT	 (CONFIG_JANUS_COMPOSITOR_KB * 1024u)
struct slot {
	lv_draw_buf_t buffer;
	gui_surface_t id;
	uint16_t owners;
};
static struct slot slots[SURFACES];
static uint32_t generation;
static size_t used;
static gui_surface_t spare;

gui_surface_t gui_surface_take(gui_surface_t id)
{
	if (id != spare)
		return 0;
	spare = 0;
	return id;
}

bool gui_surface_offer(gui_surface_t id)
{
	if (!gui_surface_hold(id))
		return false;
	gui_surface_put(spare);
	spare = id;
	return true;
}

static struct slot *get(gui_surface_t id)
{
	unsigned i = id & 15;
	return id && i < SURFACES && slots[i].owners && slots[i].id == id ? &slots[i] : NULL;
}

bool surface_shared(gui_surface_t id)
{
	struct slot *s = get(id);

	return s && s->owners > 1;
}

/* Give up what is only kept in case it is of use: whether there was anything */
static bool make_room(void)
{
	if (still_yield())
		return true;
	if (!spare)
		return scroll_give();
	gui_surface_put(gui_surface_take(spare));
	return true;
}

static gui_surface_t allocate(int32_t w, int32_t h, lv_color_format_t format,
			      enum surface_need need)
{
	unsigned i;
	uint32_t stride;
	lv_draw_buf_t *image;
	void *data;

	if (w < 1 || h < 1 || w > 65535 || h > 65535)
		return 0;
	stride = lv_draw_buf_width_to_stride(w, format);
	if (stride > LIMIT / (unsigned)h)
		return 0;
retry:
	for (i = 0; i < SURFACES && slots[i].owners; i++) {
	}
	if (i == SURFACES || stride > (LIMIT - used) / (unsigned)h) {
		if (need == SURFACE_SPARE || !make_room())
			return 0;
		goto retry;
	}
	/* A nested capture may run from a draw callback. Reserve before drawing. */
	slots[i].owners = 1;
	used += stride * h;
	/* Snapshot pixels are large and short-lived. Do not interleave them
     * with long-lived glyphs, bindings and styles in LVGL's small heap. */
	image = &slots[i].buffer;
	data = osal_malloc_aligned(LV_MAX(32, LV_DRAW_BUF_ALIGN), stride * h);
	if (!data ||
	    lv_draw_buf_init(image, w, h, format, stride, data, stride * h) != LV_RESULT_OK) {
		if (data)
			osal_free(data);
		slots[i] = (struct slot){ 0 };
		used -= stride * h;
		if (!data && need != SURFACE_SPARE && make_room())
			goto retry;
		return 0;
	}
	if (!((++generation) << 4))
		generation = 1;
	slots[i].id = (generation << 4) | i;
	return slots[i].id;
}

gui_surface_t surface_blank(int32_t w, int32_t h, enum surface_need need)
{
	return allocate(w, h, LV_COLOR_FORMAT_RGB565, need);
}

bool surface_copy(gui_surface_t to, gui_surface_t from)
{
	struct slot *out = get(to), *in = get(from);

	if (!out || !in || out->owners != 1 || out->buffer.header.w != in->buffer.header.w ||
	    out->buffer.header.h != in->buffer.header.h ||
	    out->buffer.header.stride != in->buffer.header.stride)
		return false;
	/* Not memcpy(), which in a build for size goes byte by byte */
	lv_memcpy(out->buffer.data, in->buffer.data,
		  (size_t)in->buffer.header.stride * in->buffer.header.h);
	lv_draw_buf_flush_cache(&out->buffer, NULL);
	return true;
}

/* A surface for an object, or for one pixel in divisor by divisor of it */
static gui_surface_t allocate_for(lv_obj_t *obj, lv_color_format_t format, unsigned divisor)
{
	int32_t ext;

	if (!obj || (format != LV_COLOR_FORMAT_RGB565 && format != LV_COLOR_FORMAT_ARGB8888))
		return 0;
	gui_layout(obj);
	ext = lv_obj_get_ext_draw_size(obj);
	return allocate((lv_obj_get_width(obj) + 2 * ext + divisor - 1) / divisor,
			(lv_obj_get_height(obj) + 2 * ext + divisor - 1) / divisor, format,
			SURFACE_NEEDED);
}

gui_surface_t gui_capture(lv_obj_t *obj, lv_color_format_t format)
{
	uint32_t start = ui_trace_begin();
	gui_surface_t id = allocate_for(obj, format, 1);
	struct slot *s = get(id);

	if (!s || lv_snapshot_take_to_draw_buf(obj, format, &s->buffer) != LV_RESULT_OK) {
		gui_surface_put(id);
		ui_trace_end(UI_SNAPSHOT, start, 0);
		return 0;
	}
	ui_trace_end(UI_SNAPSHOT, start, s->buffer.data_size);
	return id;
}

void gui_capture_cancel(struct gui_capture_job *job)
{
	gui_surface_put(job->pending);
	*job = (struct gui_capture_job){ 0 };
}

static void redraw(lv_layer_t *layer, const void *obj)
{
	lv_obj_redraw(layer, (lv_obj_t *)obj);
}

/* Have paint draw the part of a stable host inside clip, in the display's coordinates, into the
 * buffer that holds the area to of the display, and restore LVGL's refresh context */
static void draw_part(lv_obj_t *obj, lv_draw_buf_t *buffer, const lv_area_t *to,
		      const lv_area_t *clip, void (*paint)(lv_layer_t *, const void *),
		      const void *what)
{
	lv_display_t *old = lv_refr_get_disp_refreshing(), *display = lv_obj_get_display(obj);
	lv_layer_t *head = display->layer_head;
	lv_layer_t layer;

	lv_layer_init(&layer);
	/* What is drawn by way of a layer of its own, as a pressed key, joins the display's */
	layer.display = display;
	layer.draw_buf = buffer;
	layer.color_format = LV_COLOR_FORMAT_RGB565;
	layer.buf_area = *to;
	layer._clip_area = *clip;
	layer.phy_clip_area = *clip;
	display->layer_head = &layer;
	lv_refr_set_disp_refreshing(display);
	paint(&layer, what);
	while (layer.draw_task_head) {
		lv_draw_dispatch_wait_for_request();
		lv_draw_dispatch();
	}
	display->layer_head = head;
	lv_refr_set_disp_refreshing(old);
}

int32_t gui_rows_drawn(lv_event_t *e)
{
	const lv_layer_t *layer = lv_event_get_layer(e);
	lv_area_t at;

	lv_obj_get_coords(lv_event_get_current_target(e), &at);
	return LV_MIN(layer->_clip_area.y2, at.y2) - at.y1 + 1;
}

static void paint_list(lv_layer_t *layer, const void *of)
{
	const struct surface_list *what = of;
	uint32_t count = lv_obj_get_child_count(what->list);
	lv_draw_fill_dsc_t fill;

	lv_draw_fill_dsc_init(&fill);
	fill.color = what->ground;
	lv_draw_fill(layer, &fill, &layer->_clip_area);
	for (uint32_t i = 0; i < count; i++) {
		lv_obj_t *child = lv_obj_get_child(what->list, (int32_t)i);

		if (child != what->but)
			lv_obj_refr(layer, child);
	}
}

void surface_paint(gui_surface_t id, const lv_area_t *to, const lv_area_t *clip,
		   const struct surface_list *what)
{
	uint32_t start = ui_trace_begin();
	struct slot *s = get(id);

	if (!s)
		return;
	draw_part(what->list, &s->buffer, to, clip, paint_list, what);
	ui_trace_end(UI_CAPTURE_BAND, start, lv_area_get_size(clip) * 2);
}

bool surface_plain(const lv_obj_t *obj)
{
	return lv_obj_get_layer_type(obj) == LV_LAYER_TYPE_NONE && !lv_obj_get_ext_draw_size(obj);
}

bool gui_capture_refresh(gui_surface_t id, lv_obj_t *obj, const lv_area_t *area)
{
	uint32_t start = ui_trace_begin();
	struct slot *s = get(id);
	lv_area_t whole, part;

	if (!s || s->owners != 1 || !obj || s->buffer.header.cf != LV_COLOR_FORMAT_RGB565 ||
	    s->buffer.header.w != lv_obj_get_width(obj) ||
	    s->buffer.header.h != lv_obj_get_height(obj) || lv_obj_get_ext_draw_size(obj) ||
	    lv_obj_get_style_bg_opa(obj, 0) != LV_OPA_COVER)
		return false;
	lv_obj_get_coords(obj, &whole);
	part.x1 = LV_MAX(whole.x1, area->x1);
	part.y1 = LV_MAX(whole.y1, area->y1);
	part.x2 = LV_MIN(whole.x2, area->x2);
	part.y2 = LV_MIN(whole.y2, area->y2);
	if (part.x1 > part.x2 || part.y1 > part.y2)
		return false;
	draw_part(obj, &s->buffer, &whole, &part, redraw, obj);
	ui_trace_end(UI_CAPTURE_BAND, start, lv_area_get_size(&part) * 2);
	return true;
}

/* Render a bounded band on the GUI thread. Keep the incomplete buffer
 * private and restore LVGL's refresh context before yielding to input. */
int gui_capture_step(struct gui_capture_job *job, lv_obj_t *obj, unsigned rows, gui_surface_t *out)
{
	lv_area_t whole, clip;
	struct slot *s;
	uint32_t start = ui_trace_begin();
	unsigned count;
	lv_draw_buf_t scratch;
	void *band = NULL;
	uint32_t bytes = 0;

	*out = 0;
	if (!rows || !obj || (job->pending && job->source != obj))
		goto fail;
	if (!job->pending) {
		/* A page at rest has its picture: what has changed of it since is less to draw */
		int rc = still_share(obj, rows, out);

		if (rc >= 0)
			return rc;
		job->pending = allocate_for(obj, LV_COLOR_FORMAT_RGB565, 1);
		if (!job->pending) {
			/* Retain a quarter-size preview under pressure. Draw only a
			 * narrow strip at full size and charge both to the same budget. */
			job->pending = allocate_for(obj, LV_COLOR_FORMAT_RGB565, 4);
			job->reduced = true;
		}
		job->width = lv_obj_get_width(obj);
		job->height = lv_obj_get_height(obj);
		job->source = obj;
	}
	s = get(job->pending);
	if (!s || lv_obj_get_ext_draw_size(obj) || (unsigned)lv_obj_get_width(obj) != job->width ||
	    (unsigned)lv_obj_get_height(obj) != job->height)
		goto fail;
	count = LV_MIN(rows, job->height - job->row);
	lv_obj_get_coords(obj, &whole);
	if (job->reduced) {
		unsigned stride = lv_draw_buf_width_to_stride(job->width, LV_COLOR_FORMAT_RGB565);
		unsigned capacity = (LIMIT - used) / stride;
		count = LV_MIN(count, LV_MIN(capacity, 40u));
		if (count < job->height - job->row)
			count &= ~3u;
		if (!count)
			goto fail;
		bytes = count * stride;
		band = osal_malloc_aligned(LV_MAX(32, LV_DRAW_BUF_ALIGN), bytes);
		if (!band)
			goto fail;
		if (lv_draw_buf_init(&scratch, job->width, count, LV_COLOR_FORMAT_RGB565, stride,
				     band, bytes) != LV_RESULT_OK) {
			osal_free(band);
			goto fail;
		}
		used += bytes;
	}
	clip = whole;
	clip.y1 += job->row;
	clip.y2 = clip.y1 + count - 1;
	if (band)
		lv_memzero(band, bytes);
	else if (lv_obj_get_style_bg_opa(obj, 0) != LV_OPA_COVER)
		lv_memzero(s->buffer.data + s->buffer.header.stride * job->row,
			   s->buffer.header.stride * count);

	draw_part(obj, band ? &scratch : &s->buffer, band ? &clip : &whole, &clip, redraw, obj);
	if (band) {
		for (unsigned y = 0; y < count; y += 4) {
			uint16_t *dst = lv_draw_buf_goto_xy(&s->buffer, 0, (job->row + y) / 4);
			uint16_t *src = lv_draw_buf_goto_xy(&scratch, 0, LV_MIN(y + 2, count - 1));
			for (unsigned x = 0; x < job->width; x += 4)
				dst[x / 4] = src[LV_MIN(x + 2, job->width - 1)];
		}
		osal_free(band);
		used -= bytes;
	}
	ui_trace_end(UI_CAPTURE_BAND, start, count * job->width * 2);
	job->row += count;
	if (job->row < job->height)
		return 0;
	*out = job->pending;
	*job = (struct gui_capture_job){ 0 };
	return 1;
fail:
	gui_capture_cancel(job);
	ui_trace_end(UI_CAPTURE_BAND, start, 0);
	return -1;
}

bool gui_surface_hold(gui_surface_t id)
{
	struct slot *s = get(id);
	if (!s || s->owners == UINT16_MAX)
		return false;
	s->owners++;
	return true;
}

void gui_surface_put(gui_surface_t id)
{
	struct slot *s = get(id);
	if (!s || --s->owners)
		return;
	used -= s->buffer.data_size;
	osal_free(s->buffer.data);
	*s = (struct slot){ 0 };
}

const lv_draw_buf_t *gui_surface_image(gui_surface_t id)
{
	struct slot *s = get(id);
	return s ? &s->buffer : NULL;
}

size_t gui_surface_bytes(void)
{
	return used;
}
