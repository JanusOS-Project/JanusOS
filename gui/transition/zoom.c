// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The zoom: the caller's image of a page goes from one rectangle to another, as a face shrinks
 * into the face picker's card or grows out of it. The image is stretched to its object's size,
 * which LVGL draws a few lines at a time, so a frame needs no layer the size of the image; the
 * image's own memory, the caller's, is all it takes.
 *
 * An RGB565 image is not stretched by LVGL, though: the zoom keeps a buffer of its own, the
 * size of the larger rectangle, scales the image into it each frame, each pixel the average of
 * those of the image it covers, so that text keeps its strokes on the way down, with its corners
 * rounded off in black, and shows that, which LVGL then copies as it is. Ending smaller than the
 * image, it scales the image itself to the end, in its own memory (shrink_source()), which
 * LVGL copies too, rather than the image stretched by LVGL, a pixel here and there, for the
 * frames until the caller has the page there itself; and takes no memory for it.
 *
 * For other formats or when allocation fails, LVGL stretches the image. A parent
 * clips the image to rounded corners. Only the top and bottom strips need an
 * ARGB8888 layer, each as tall as the radius. The middle rows draw directly.
 */
#include "trace/ui.h"
#include "core/rgb565.h"
#include "transition/run.h"

#include <string.h>

/* At progress p each edge is p of the way from where it was to where it goes */
static int32_t between(int32_t a, int32_t b, int32_t p)
{
	return a + (int32_t)((int64_t)(b - a) * p / TR_ONE);
}

/*
 * How far into row y, of h, a corner of radius rad reaches from either side: rad less the
 * width of the circle at that height, counted from the middle of the row
 */
static int32_t corner_inset(int32_t y, int32_t h, int32_t rad)
{
	int32_t dy = y < rad ? rad - y : (y >= h - rad ? y - (h - rad - 1) : 0);
	int32_t k, q = 0;

	if (dy == 0)
		return 0;
	k = rad * rad - (dy - 1) * (dy - 1);
	while ((q + 1) * (q + 1) <= k)
		q++;
	return rad - q;
}

/* The first and the last n pixels of row y of buf, w wide, black */
static void black_ends(lv_draw_buf_t *buf, int32_t y, int32_t w, int32_t n)
{
	uint16_t *row = (uint16_t *)(buf->data + (size_t)y * buf->header.stride);

	memset(row, 0, (size_t)n * sizeof(*row));
	memset(row + w - n, 0, (size_t)n * sizeof(*row));
}

/* The rectangle the zoom has at progress p */
static void area_at(const struct tr_run *r, int32_t p, lv_area_t *a)
{
	a->x1 = between(r->from.x1, r->to_area.x1, p);
	a->y1 = between(r->from.y1, r->to_area.y1, p);
	a->x2 = between(r->from.x2, r->to_area.x2, p);
	a->y2 = between(r->from.y2, r->to_area.y2, p);
}

/*
 * The source scaled into buf at w by h, no larger than buf (gui_rgb565_shrink()), with corners of
 * radius rad black; buf's header says that size, its stride stays as it was
 */
static void draw_scaled(lv_draw_buf_t *buf, const lv_image_dsc_t *src, int32_t w, int32_t h,
			int32_t rad)
{
	uint32_t start = ui_trace_begin();
	uint32_t sstride = src->header.stride ? src->header.stride : (uint32_t)src->header.w * 2;

	w = LV_MIN(w, (int32_t)(buf->header.stride / 2));
	h = LV_MIN(h, (int32_t)(buf->data_size / buf->header.stride));
	rad = LV_MIN(rad, LV_MIN(w, h) / 2);
	gui_rgb565_shrink(src->data, sstride, src->header.w, src->header.h, buf->data,
			  buf->header.stride, w, h);
	/* rad is at most half of h: the rows of the top corners and of the bottom ones are apart */
	for (int32_t y = 0; y < rad; y++) {
		black_ends(buf, y, w, corner_inset(y, h, rad));
		black_ends(buf, h - 1 - y, w, corner_inset(h - 1 - y, h, rad));
	}
	buf->header.w = w;
	buf->header.h = h;
	ui_trace_end(UI_CPU_SCALE, start, (uint32_t)w * h);
}

/* The source scaled into the zoom's buffer as the zoom is at r->p, and shown at that size */
static void scale(struct tr_run *r)
{
	lv_area_t a;

	area_at(r, r->p, &a);
	draw_scaled(r->buf, r->src, lv_area_get_width(&a), lv_area_get_height(&a),
		    between(r->radius[0], r->radius[1], r->p));
	r->stale = false;
	/* Its size again, from the header; and the area it covers drawn anew */
	lv_image_set_src(r->obj[OUT], r->buf);
}

/*
 * At the end of a zoom down: the source itself scaled to the end, as the frames were, in its own
 * memory, which gui_rgb565_shrink() may write over as it goes as long as it shrinks. Only for a
 * source that is an LVGL draw buffer one may write to and that is no smaller than the end either
 * way; false otherwise, the source as it was.
 */
static bool shrink_source(struct tr_run *r)
{
	lv_draw_buf_t *src = (lv_draw_buf_t *)r->src;
	int32_t w = lv_area_get_width(&r->to_area), h = lv_area_get_height(&r->to_area);

	if (src->header.magic != LV_IMAGE_HEADER_MAGIC ||
	    !lv_draw_buf_has_flag(src, LV_IMAGE_FLAGS_MODIFIABLE) || w > (int32_t)src->header.w ||
	    h > (int32_t)src->header.h ||
	    (w == (int32_t)src->header.w && h == (int32_t)src->header.h))
		return false;
	draw_scaled(src, (const lv_image_dsc_t *)src, w, h, r->radius[1]);
	/* The same source, its size again from the header */
	lv_image_set_src(r->obj[OUT], src);
	return true;
}

/*
 * Before LVGL lays out and draws a frame, the buffer scaled to the zoom's latest place, once:
 * the zoom's steps come as often as frames, but not in step with them, and a step that no frame
 * shows need not be scaled
 */
static void refr_start(lv_event_t *e)
{
	struct tr_run *r = lv_event_get_user_data(e);

	if (r->buf != NULL && r->stale)
		scale(r);
}

static void apply(struct tr_run *r, int32_t p)
{
	lv_area_t a;
	int32_t x1, y1, x2, y2;

	area_at(r, p, &a);
	x1 = a.x1;
	y1 = a.y1;
	x2 = a.x2;
	y2 = a.y2;
	r->p = p;
	if (!r->src)
		lv_obj_set_style_radius(r->obj[OUT], between(r->radius[0], r->radius[1], p), 0);
	if (r->clip != NULL) {
		lv_obj_set_pos(r->clip, x1, y1);
		lv_obj_set_size(r->clip, x2 - x1 + 1, y2 - y1 + 1);
		lv_obj_set_style_radius(r->clip, between(r->radius[0], r->radius[1], p), 0);
		/* In the box, the image fills it */
		x2 -= x1;
		y2 -= y1;
		x1 = 0;
		y1 = 0;
	}
	lv_obj_set_pos(r->obj[OUT], x1, y1);
	lv_obj_set_size(r->obj[OUT], x2 - x1 + 1, y2 - y1 + 1);
	if (r->buf != NULL) {
		/* Scaled by refr_start(); and drawn again even if only the radius changed */
		r->stale = true;
		lv_obj_invalidate(r->obj[OUT]);
	}
}

/*
 * The zoom's own buffer for the image's source, if the source is an RGB565 image and there is
 * memory for one the size of the larger of the two rectangles; NULL otherwise
 */
static lv_draw_buf_t *own_buffer(lv_obj_t *img, const lv_area_t *from, const lv_area_t *to)
{
	const void *src = lv_image_get_src(img);
	const lv_image_dsc_t *dsc = src;
	uint32_t width, height;

	if (src == NULL || lv_image_src_get_type(src) != LV_IMAGE_SRC_VARIABLE ||
	    dsc->header.cf != LV_COLOR_FORMAT_RGB565 || dsc->header.w <= 0 || dsc->header.h <= 0)
		return NULL;
	width = LV_MAX(lv_area_get_width(from), lv_area_get_width(to));
	height = LV_MAX(lv_area_get_height(from), lv_area_get_height(to));
	if (CONFIG_JANUS_ZOOM_BUFFER_KB &&
	    (uint64_t)lv_draw_buf_width_to_stride(width, LV_COLOR_FORMAT_RGB565) * height >
		    CONFIG_JANUS_ZOOM_BUFFER_KB * 1024U)
		return NULL;
	return lv_draw_buf_create(width, height, LV_COLOR_FORMAT_RGB565, LV_STRIDE_AUTO);
}

/* The box that rounds the image's corners, in the image's place, with the image in it */
static lv_obj_t *clip_box(lv_obj_t *img)
{
	lv_obj_t *box = lv_obj_create(lv_obj_get_parent(img));

	lv_obj_remove_style_all(box);
	lv_obj_set_ignore_layout(box, true);
	lv_obj_set_clickable(box, false);
	lv_obj_set_scrollable(box, false);
	lv_obj_set_style_clip_corner(box, true, 0);
	lv_obj_set_parent(img, box);
	return box;
}

/* At the end: the image back with its parent, in front, at the end rectangle; the box gone */
static void unclip(struct tr_run *r)
{
	lv_obj_t *img = r->obj[OUT];

	lv_obj_set_parent(img, lv_obj_get_parent(r->clip));
	lv_obj_set_pos(img, r->to_area.x1, r->to_area.y1);
	lv_obj_delete(r->clip);
	r->clip = NULL;
}

/* The image stays, at the end rectangle, for the caller to take away; done may start the next */
static void end(struct tr_run *r)
{
	void (*done)(void *user, bool completed) = r->done;
	void *user = r->user;

	apply(r, TR_ONE);
	if (r->clip != NULL)
		unclip(r);
	if (r->buf != NULL) {
		/*
		 * The caller's source back, stretched to the end rectangle, before the buffer goes;
		 * shrunk, the source then scaled to the end as the frames were
		 */
		lv_display_remove_event_cb_with_user_data(lv_obj_get_display(r->obj[OUT]),
							  refr_start, r);
		lv_image_set_inner_align(r->obj[OUT], LV_IMAGE_ALIGN_STRETCH);
		lv_image_set_src(r->obj[OUT], r->src);
		lv_draw_buf_destroy(r->buf);
		r->buf = NULL;
		shrink_source(r);
	}
	r->active = false;
	if (done != NULL)
		done(user, true);
}

static bool proper(const lv_area_t *a)
{
	return a != NULL && lv_area_get_width(a) > 0 && lv_area_get_height(a) > 0;
}

static void frame(void *user, int32_t value, bool final)
{
	struct tr_run *r = user;
	if (final)
		end(r);
	else
		apply(r, value);
}

struct tr_run *tr_zoom(lv_obj_t *img, const lv_area_t *from, const lv_area_t *to, int32_t r_from,
		       int32_t r_to, void (*done)(void *user, bool completed), void *user)
{
	struct tr_run *r;

	if (img == NULL || !proper(from) || !proper(to) || r_from < 0 || r_to < 0)
		return NULL;
	r = tr_claim(NULL, img);
	if (!r)
		return NULL;
	r->kind = TR_KIND_ZOOM;
	r->obj[OUT] = img;
	r->from = *from;
	r->to_area = *to;
	r->radius[0] = r_from;
	r->radius[1] = r_to;
	r->done = done;
	r->user = user;
	r->active = true;
	/*
	 * When LVGL stretches it: to the object's size, which LVGL turns into the image's scale on
	 * each change, and each pixel the nearest of the image's, not a blend of four, about a
	 * tenth less work a frame, the steps it leaves along the edges moving on before they show
	 */
	if (lv_obj_check_type(img, &lv_image_class)) {
		lv_image_set_inner_align(img, LV_IMAGE_ALIGN_STRETCH);
		lv_image_set_antialias(img, false);
		r->src = lv_image_get_src(img);
	}
	lv_obj_set_ignore_layout(img, true);
	/* An image over the pages that took input would keep it from them */
	lv_obj_set_clickable(img, false);
	lv_obj_set_hidden(img, false);
	lv_obj_move_foreground(img);
	if (r->src)
		r->buf = own_buffer(img, from, to);
	if (r->buf != NULL) {
		/* As it is: stretched by an earlier zoom, the image may have a scale still */
		lv_image_set_inner_align(img, LV_IMAGE_ALIGN_TOP_LEFT);
		lv_image_set_scale(img, LV_SCALE_NONE);
		lv_display_add_event_cb(lv_obj_get_display(img), refr_start, LV_EVENT_REFR_START,
					r);
	} else if (r->src && (r_from > 0 || r_to > 0)) {
		r->clip = clip_box(img);
	}
	apply(r, 0);
	/* The first frame's, at once, as for a zoom LVGL stretches */
	if (r->buf != NULL)
		scale(r);
	gui_motion_to(&r->motion, TR_ONE, CONFIG_JANUS_TR_ZOOM_MS, frame, r);
	return r;
}

void tr_zoom_finish(struct tr_run *r)
{
	gui_motion_stop(&r->motion);
	end(r);
}
