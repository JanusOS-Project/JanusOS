// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Small pictures of watch faces, for the picker.
 *
 * A picture of a face is a still: the face is built incrementally off screen (render.c), drawn
 * once at the size of the screen and shrunk, the big picture freed at once. A face shown live is
 * built at full size instead, scaled down, on a display of its own that draws into a picture, so
 * that its time goes on and only what changes is drawn again (struct live).
 *
 * All of it runs on the gui thread.
 */
#include "gui/measure.h"
#include "core/rgb565.h"
#include "gui/face.h"
#include "gui/gui.h"
#include "watchface/watchface.h"

#include <stdint.h>
#include <string.h>

/*
 * src, RGB565, shrunk to a new w by h RGB565 buffer (gui_rgb565_shrink()), so that thin lines
 * fade rather than break up. NULL if memory ran out.
 */
lv_draw_buf_t *gui_face_thumbnail(const lv_draw_buf_t *src, int32_t w, int32_t h)
{
	lv_draw_buf_t *dst;

	if (!src || src->header.cf != LV_COLOR_FORMAT_RGB565 || w <= 0 || h <= 0 ||
	    (uint32_t)w > src->header.w || (uint32_t)h > src->header.h)
		return NULL;
	dst = lv_draw_buf_create(w, h, LV_COLOR_FORMAT_RGB565, 0);

	if (dst != NULL)
		gui_rgb565_shrink(src->data, src->header.stride, src->header.w, src->header.h,
				  dst->data, dst->header.stride, w, h);
	return dst;
}

struct preview {
	lv_obj_t *img;
	lv_draw_buf_t *buf;
	int32_t w;
	int32_t h;
	struct face_render render;
	bool active;
};

static void preview_deleted(lv_event_t *e)
{
	struct preview *p = lv_event_get_user_data(e);

	if (p->active) {
		gui_cancel(p);
		watchface_render_cancel(&p->render);
		p->active = false;
	}
	if (p->buf)
		lv_draw_buf_destroy(p->buf);
	lv_free(p);
}

static void preview_step(void *owner)
{
	struct preview *p = owner;
	lv_draw_buf_t *full = NULL;
	int rc = watchface_render_step(&p->render, &full);

	if (rc == 0) {
		if (gui_schedule(preview_step, p, true) != 0) {
			watchface_render_cancel(&p->render);
			p->active = false;
		}
		return;
	}
	p->active = false;
	if (rc > 0 && full) {
		p->buf = gui_face_thumbnail(full, p->w, p->h);
		lv_draw_buf_destroy(full);
		if (p->buf)
			lv_image_set_src(p->img, p->buf);
	}
}

lv_obj_t *gui_face_preview(lv_obj_t *parent, const char *name, int32_t w, int32_t h)
{
	struct preview *p;
	lv_obj_t *img;

	if (parent == NULL || name == NULL || w <= 0 || h <= 0 || !watchface_known(name))
		return NULL;
	p = lv_malloc_zeroed(sizeof(*p));
	if (!p)
		return NULL;
	img = lv_image_create(parent);
	if (!img) {
		lv_free(p);
		return NULL;
	}
	lv_obj_set_clickable(img, false);
	lv_obj_set_size(img, w, h);
	p->img = img;
	p->w = w;
	p->h = h;
	lv_obj_add_event_cb(img, preview_deleted, LV_EVENT_DELETE, p);
	if (watchface_render_begin(&p->render, name) == 0) {
		if (gui_schedule(preview_step, p, true) == 0)
			p->active = true;
		else
			watchface_render_cancel(&p->render);
	}
	return img;
}

/*
 * How far the live face's opaque frame reaches past the face on each side, at full size. LVGL
 * draws a scaled object into a layer of its own, 5 px larger all round than what shows of it;
 * a layer within an opaque object needs no alpha, which halves it (RGB565 rather than ARGB8888:
 * some 300 KB rather than 650 KB for a whole face on a 410 by 494 screen).
 */
#define LIVE_FRAME 16

/*
 * A face shown live: built at full size and scaled, on a display of its own the size of the box,
 * which is never on a screen and draws into buf; an image in the box shows buf. LVGL redraws the
 * face there as it does on a screen, only what changed, the second once a second, and the box
 * shows the picture: moving the box, as the picker's strip scrolls, moves a picture and draws no
 * face. disp is NULL once the face is let go of, gui_face_still(); buf goes with img.
 */
struct live {
	lv_display_t *disp;
	lv_draw_buf_t *buf;
	lv_obj_t *img;
	lv_obj_t *inner;
	struct face_build job;
};

/*
 * The face's display drew area into buf: the image shows it, and is told so. Its first drawing
 * is the whole face: only then has the image buf to show, and shows at all.
 */
static void live_flush(lv_display_t *disp, const lv_area_t *area, uint8_t *px_map)
{
	struct live *l = lv_display_get_user_data(disp);
	lv_area_t a = *area, c;

	LV_UNUSED(px_map);
	if (l->inner) {
		lv_display_flush_ready(disp);
		return;
	}
	if (lv_image_get_src(l->img) != NULL) {
		lv_obj_get_coords(l->img, &c);
		lv_area_move(&a, c.x1, c.y1);
		lv_obj_invalidate_area(l->img, &a);
	}
	if (lv_display_flush_is_last(disp)) {
		if (lv_image_get_src(l->img) == NULL) {
			lv_image_set_src(l->img, l->buf);
			lv_obj_set_hidden(l->img, false);
		}
		lv_obj_send_event(l->img, LV_EVENT_REFRESH, NULL);
	}
	lv_display_flush_ready(disp);
}

static void live_stop(struct live *l)
{
	if (l->disp == NULL)
		return;
	watchface_abort(&l->job);
	/* The face and its screens go with the display, buf stays */
	lv_display_delete(l->disp);
	l->disp = NULL;
}

static void live_deleted(lv_event_t *e)
{
	struct live *l = lv_event_get_user_data(e);

	live_stop(l);
	lv_draw_buf_destroy(l->buf);
	lv_free(l);
}

/*
 * Parent for a face in scr, at the size of the screen dw by dh and scaled to w: the face's top
 * left at scr's, its opaque frame outside, clipped. NULL if it does not build.
 */
static lv_obj_t *scaled_parent(lv_obj_t *scr, int32_t dw, int32_t dh, int32_t w)
{
	int32_t scale = w * LV_SCALE_NONE / dw;
	lv_obj_t *holder, *inner;

	holder = lv_obj_create(scr);
	lv_obj_remove_style_all(holder);
	lv_obj_set_ignore_layout(holder, true);
	lv_obj_set_size(holder, dw + 2 * LIVE_FRAME, dh + 2 * LIVE_FRAME);
	lv_obj_set_pos(holder, -LIVE_FRAME * scale / LV_SCALE_NONE,
		       -LIVE_FRAME * scale / LV_SCALE_NONE);
	lv_obj_set_style_bg_color(holder, lv_color_black(), 0);
	lv_obj_set_style_bg_opa(holder, LV_OPA_COVER, 0);
	lv_obj_set_style_transform_scale(holder, scale, 0);
	lv_obj_set_style_transform_pivot_x(holder, 0, 0);
	lv_obj_set_style_transform_pivot_y(holder, 0, 0);
	inner = lv_obj_create(holder);
	lv_obj_remove_style_all(inner);
	lv_obj_set_pos(inner, LIVE_FRAME, LIVE_FRAME);
	lv_obj_set_size(inner, dw, dh);
	return inner;
}

/*
 * Black round the corners of scr, w by h, rounded by r: a border, all of it outside scr but at
 * the corners, whose inner edge is scr's edge rounded by r. Its outer edge, rounded by r plus
 * its width round the same centres, has to reach scr's corners, r * (sqrt(2) - 1) from the
 * centres' arcs: r / 2 is enough.
 */
static void round_corners(lv_obj_t *scr, int32_t w, int32_t h, int32_t r)
{
	int32_t bw = r / 2 + 1;
	lv_obj_t *mask;

	if (r <= 0)
		return;
	mask = lv_obj_create(scr);
	lv_obj_remove_style_all(mask);
	lv_obj_set_ignore_layout(mask, true);
	lv_obj_set_pos(mask, -bw, -bw);
	lv_obj_set_size(mask, w + 2 * bw, h + 2 * bw);
	lv_obj_set_style_radius(mask, r + bw, 0);
	lv_obj_set_style_border_width(mask, bw, 0);
	lv_obj_set_style_border_color(mask, lv_color_black(), 0);
	lv_obj_set_style_border_opa(mask, LV_OPA_COVER, 0);
}

static lv_obj_t *live_create(lv_obj_t *box, const char *name, bool incremental)
{
	lv_display_t *screen;
	int32_t dw, dh, w, h;
	struct live *l;
	lv_obj_t *scr;

	if (box == NULL)
		return NULL;
	screen = lv_obj_get_display(box);
	dw = lv_display_get_horizontal_resolution(screen);
	dh = lv_display_get_vertical_resolution(screen);
	gui_layout(box);
	w = lv_obj_get_content_width(box);
	h = lv_obj_get_content_height(box);
	if (w <= 0 || h <= 0)
		return NULL;
	l = lv_malloc_zeroed(sizeof(*l));
	if (l == NULL)
		return NULL;
	l->buf = lv_draw_buf_create(w, h, LV_COLOR_FORMAT_RGB565, 0);
	l->disp = lv_display_create(w, h);
	if (l->buf == NULL || l->disp == NULL)
		goto fail;
	lv_display_set_color_format(l->disp, LV_COLOR_FORMAT_RGB565);
	lv_display_set_draw_buffers(l->disp, l->buf, NULL);
	lv_display_set_render_mode(l->disp, LV_DISPLAY_RENDER_MODE_DIRECT);
	lv_display_set_flush_cb(l->disp, live_flush);
	lv_display_set_user_data(l->disp, l);
	/* The face looks as it would on the screen */
	lv_display_set_theme(l->disp, lv_display_get_theme(screen));
	scr = lv_display_get_screen_active(l->disp);
	lv_obj_remove_style_all(scr);
	lv_obj_set_style_bg_color(scr, lv_color_black(), 0);
	lv_obj_set_style_bg_opa(scr, LV_OPA_COVER, 0);
	l->inner = scaled_parent(scr, dw, dh, w);
	if (incremental) {
		lv_obj_set_hidden(lv_obj_get_parent(l->inner), true);
	} else {
		if (!watchface_build(l->inner, name))
			goto fail;
		l->inner = NULL;
	}
	/*
	 * Drawn a refresh period from now, not on this turn of the gui, which has built it, as
	 * lv_display_create() would have it
	 */
	lv_timer_reset(lv_display_get_refr_timer(l->disp));
	/* The content's corners: the box's, round the same centres, its border and padding in */
	round_corners(scr, w, h,
		      LV_MAX(lv_obj_get_style_radius(box, LV_PART_MAIN) -
				     lv_obj_get_style_border_width(box, LV_PART_MAIN) -
				     lv_obj_get_style_pad_left(box, LV_PART_MAIN),
			     0));
	l->img = lv_image_create(box);
	lv_obj_set_clickable(l->img, false);
	lv_obj_set_ignore_layout(l->img, true);
	lv_obj_set_pos(l->img, 0, 0);
	lv_obj_set_size(l->img, w, h);
	/* Hidden, with no picture, till the face's display has drawn it whole into buf */
	lv_obj_set_hidden(l->img, true);
	lv_obj_add_event_cb(l->img, live_deleted, LV_EVENT_DELETE, l);
	return l->img;
fail:
	if (l->disp)
		lv_display_delete(l->disp);
	if (l->buf)
		lv_draw_buf_destroy(l->buf);
	lv_free(l);
	return NULL;
}

/* The struct live of an image gui_face_live() returned; NULL for anything else */
static struct live *live_of(lv_obj_t *obj)
{
	uint32_t n = obj ? lv_obj_get_event_count(obj) : 0;

	for (uint32_t i = 0; i < n; i++) {
		lv_event_dsc_t *d = lv_obj_get_event_dsc(obj, i);

		if (lv_event_dsc_get_cb(d) == live_deleted)
			return lv_event_dsc_get_user_data(d);
	}
	return NULL;
}

lv_obj_t *gui_face_live(lv_obj_t *box, const char *name)
{
	return live_create(box, name, false);
}

int gui_face_live_step(lv_obj_t *box, const char *name, lv_obj_t **image)
{
	struct live *l;
	int rc;
	if (!image || !box)
		return -1;
	if (!*image) {
		*image = live_create(box, name, true);
		return *image ? 0 : -1;
	}
	l = live_of(*image);
	if (!l || !l->inner || !l->disp || lv_obj_get_parent(*image) != box)
		return -1;
	rc = watchface_step(&l->job, l->inner, name);
	if (rc > 0) {
		lv_obj_set_hidden(lv_obj_get_parent(l->inner), false);
		l->inner = NULL;
		lv_obj_invalidate(lv_display_get_screen_active(l->disp));
		lv_timer_reset(lv_display_get_refr_timer(l->disp));
	}
	return rc;
}

void gui_face_still(lv_obj_t *live)
{
	struct live *l = live_of(live);

	if (l)
		live_stop(l);
}
