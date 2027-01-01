// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * gui tests: the slide, the fade and the zoom. Two boxes the size of the screen, side by side in
 * the slide, stand for two pages; the images that carry the motion are the screen's image
 * children. The fade's and the zoom's image of a page is the test's own, as a caller makes it.
 */
#include "harness.h"

#include "gui/gui.h"
#include "gui/transition.h"
#include "gui/still.h"
#include "gui/compositor.h"
#include "gui/motion.h"
#include "loader/loader.h"
#include "src/stdlib/builtin/lv_tlsf.h"

#include <stdlib.h>
#include <string.h>

static struct {
	int n;
	bool completed;
	void *user;
} s_done;

/* The array of a screen's children and that of an object's styles can move on resize. TLSF keeps a
 * tail smaller than one free block plus its header with each. Require the exact same number of
 * allocations. */
static void check_released(lv_mem_monitor_t before, lv_mem_monitor_t after)
{
	size_t split = lv_tlsf_block_size_min() + lv_tlsf_alloc_overhead();

	CHECK_EQ(after.used_cnt, before.used_cnt);
	CHECK(before.free_size < after.free_size + 2 * split);
}

static void on_done(void *user, bool completed)
{
	s_done.n++;
	s_done.completed = completed;
	s_done.user = user;
}

/* A page: opaque, so captured in RGB565, with something in it to capture */
static lv_obj_t *box(lv_color_t color)
{
	lv_obj_t *b = lv_obj_create(lv_screen_active());

	lv_obj_remove_style_all(b);
	lv_obj_set_size(b, LV_PCT(100), LV_PCT(100));
	lv_obj_set_style_bg_color(b, color, 0);
	lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
	lv_label_create(b);
	return b;
}

/* The image of the screen at index i among the images, or NULL */
static lv_obj_t *image(uint32_t i)
{
	lv_obj_t *scr = lv_screen_active();

	for (uint32_t k = 0; k < lv_obj_get_child_count(scr); k++) {
		lv_obj_t *c = lv_obj_get_child(scr, (int32_t)k);

		if (lv_obj_check_type(c, &lv_image_class) && i-- == 0)
			return c;
	}
	return NULL;
}

static uint32_t images(void)
{
	uint32_t n = 0;

	while (image(n) != NULL)
		n++;
	return n;
}

/* ms of time, a turn of the gui every 5 */
static void run_for(uint32_t ms)
{
	for (uint32_t t = 0; t < ms; t += 5) {
		osal_sleep_ms(5);
		gui_step();
	}
}

static bool hidden(lv_obj_t *obj)
{
	return lv_obj_is_hidden(obj);
}

/*
 * Where the incoming image is, drawn over the outgoing one, which comes first; with the layout
 * brought up to date, which is when positions take effect
 */
static int32_t in_x(void)
{
	lv_obj_update_layout(lv_screen_active());
	return lv_obj_get_x(image(1));
}

static int32_t out_x(void)
{
	lv_obj_update_layout(lv_screen_active());
	return lv_obj_get_x(image(0));
}

/*
 * The screen while the picture b, in at x, comes over the picture a, moved out to x: each row the
 * rest of a's and the start of b's, to the pixel. The view of a slide draws both
 */
static void check_slid(const lv_draw_buf_t *a, int32_t out, const lv_draw_buf_t *b, int32_t in)
{
	lv_draw_buf_t *shot = lv_snapshot_take(lv_screen_active(), LV_COLOR_FORMAT_RGB565);
	int bad = 0;

	CHECK(shot != NULL);
	if (!shot)
		return;
	for (int32_t y = 0; y < (int32_t)a->header.h; y++) {
		const uint16_t *row = lv_draw_buf_goto_xy(shot, 0, y);

		if (in) /* at 0 nothing is left of a, and -out is past its last column */
			bad += memcmp(row, lv_draw_buf_goto_xy(a, -out, y), in * 2) != 0;
		bad += memcmp(row + in, lv_draw_buf_goto_xy(b, 0, y), (a->header.w - in) * 2) != 0;
	}
	CHECK_EQ(bad, 0);
	lv_draw_buf_destroy(shot);
}

/*
 * The fade, from page a, shown, to b, hidden: an image of a over b goes from opaque to clear in
 * CONFIG_JANUS_TR_FADE_MS, with b shown from the start
 */
static void check_fade(lv_obj_t *a, lv_obj_t *b)
{
	lv_draw_buf_t *snap;
	lv_obj_t *img;
	lv_mem_monitor_t before, after;
	struct tr_run *r;
	uint32_t t0;
	int n = s_done.n;

	CHECK(!hidden(a) && hidden(b));
	gui_step();
	lv_mem_monitor(&before);
	snap = lv_snapshot_take(a, LV_COLOR_FORMAT_RGB565);
	CHECK(snap != NULL);
	if (snap == NULL)
		return;
	img = lv_image_create(lv_screen_active());
	lv_image_set_src(img, snap);
	lv_obj_set_clickable(img, true);
	lv_obj_set_hidden(a, true);
	CHECK(tr_fade(NULL, img, on_done, NULL) == NULL);
	CHECK(tr_fade(b, NULL, on_done, NULL) == NULL);
	CHECK(tr_fade(b, b, on_done, NULL) == NULL);
	CHECK(!tr_busy());

	/* b at once, under the image, which is opaque and takes no input */
	t0 = osal_time_ms();
	r = tr_fade(b, img, on_done, &s_done);
	CHECK(r != NULL && tr_busy());
	CHECK(!hidden(b) && !hidden(img));
	CHECK(lv_obj_get_index(img) > lv_obj_get_index(b));
	CHECK(!lv_obj_is_clickable(img));
	CHECK_EQ(lv_obj_get_style_opa(img, 0), LV_OPA_COVER);
	/* Nothing a finger does moves it */
	tr_drag(r, TR_ONE / 2);
	tr_release(r, false);
	CHECK(tr_busy());
	CHECK_EQ(lv_obj_get_style_opa(img, 0), LV_OPA_COVER);

	/* Half way, about half clear */
	run_for(CONFIG_JANUS_TR_FADE_MS / 2);
	CHECK(lv_obj_get_style_opa(img, 0) > LV_OPA_20);
	CHECK(lv_obj_get_style_opa(img, 0) < LV_OPA_80);
	CHECK_EQ(s_done.n, n);
	while (tr_busy() && osal_time_ms() - t0 < 2 * CONFIG_JANUS_TR_FADE_MS)
		run_for(5);
	CHECK(!tr_busy());
	CHECK(osal_time_ms() - t0 >= CONFIG_JANUS_TR_FADE_MS);
	CHECK(osal_time_ms() - t0 <= CONFIG_JANUS_TR_FADE_MS + 40);
	CHECK_EQ(s_done.n, n + 1);
	CHECK(s_done.completed);
	CHECK(s_done.user == &s_done);
	/* The image hidden, with no opacity of its own left; b as it was */
	CHECK(hidden(img) && !hidden(b));
	CHECK_EQ(lv_obj_get_style_opa(img, 0), LV_OPA_COVER);

	/* tr_finish(tr_for(img)) ends it faded out, as there is no way back */
	tr_fade(b, img, on_done, NULL);
	run_for(CONFIG_JANUS_TR_FADE_MS / 2);
	tr_finish(tr_for(img));
	CHECK(!tr_busy());
	CHECK_EQ(s_done.n, n + 2);
	CHECK(s_done.completed);
	CHECK(hidden(img) && !hidden(b));

	/* A slide ends the fade first, and a fade the slide */
	tr_fade(b, img, on_done, NULL);
	CHECK(tr_start(a, b, TR_FROM_RIGHT, 0, on_done, NULL) != NULL);
	CHECK_EQ(s_done.n, n + 3);
	CHECK(s_done.completed);
	CHECK(hidden(img));
	CHECK(tr_fade(b, img, on_done, NULL) != NULL);
	CHECK_EQ(s_done.n, n + 4);
	CHECK(s_done.completed);
	CHECK_EQ(images(), 1);
	tr_finish(tr_for(img));
	CHECK_EQ(s_done.n, n + 5);
	CHECK(!hidden(b));

	/*
	 * Nothing kept once the image is gone: the room for its own style, made by the first fade,
	 * stays with it until then. Counted in blocks, not bytes: the screen's array of children,
	 * grown for the image and shrunk back, may take a free block larger than it asks
	 * for, as LVGL's allocator does not split off a rest too small to be a block
	 */
	lv_obj_delete(img);
	lv_draw_buf_destroy(snap);
	gui_step();
	lv_mem_monitor(&after);
	check_released(before, after);
}

/* Where obj is, x, y, width and height, with the layout brought up to date */
static void check_place(lv_obj_t *obj, int32_t x, int32_t y, int32_t w, int32_t h, int32_t slack)
{
	lv_obj_update_layout(lv_screen_active());
	CHECK(abs(lv_obj_get_x(obj) - x) <= slack);
	CHECK(abs(lv_obj_get_y(obj) - y) <= slack);
	CHECK(abs(lv_obj_get_width(obj) - w) <= slack);
	CHECK(abs(lv_obj_get_height(obj) - h) <= slack);
}

/* The image drawn at its object's size: LVGL's scale for it, in 1/256 */
static void check_stretched(lv_obj_t *img, int32_t w, int32_t h)
{
	CHECK_EQ(lv_image_get_scale_x(img), lv_obj_get_width(img) * LV_SCALE_NONE / w);
	CHECK_EQ(lv_image_get_scale_y(img), lv_obj_get_height(img) * LV_SCALE_NONE / h);
}

/*
 * The image shown from the zoom's own buffer, once drawn: not the caller's source, and as large as
 * its object, unscaled, with page a's colour in the middle and, with a radius, black at the corners
 */
static void check_scaled(lv_obj_t *img, const lv_draw_buf_t *snap, lv_obj_t *a, bool round)
{
	const lv_draw_buf_t *buf;
	uint16_t colour = lv_color_to_u16(lv_obj_get_style_bg_color(a, 0));
	int32_t w, h;

	/* As the next frame draws it: the zoom scales its buffer just before a frame */
	lv_refr_now(NULL);
	buf = lv_image_get_src(img);
	w = lv_obj_get_width(img);
	h = lv_obj_get_height(img);

	CHECK(lv_obj_get_parent(img) == lv_screen_active());
	CHECK(buf != NULL && buf != snap);
	if (buf == NULL || buf == snap)
		return;
	CHECK_EQ(buf->header.cf, LV_COLOR_FORMAT_RGB565);
	CHECK_EQ(buf->header.w, w);
	CHECK_EQ(buf->header.h, h);
	CHECK_EQ(lv_image_get_scale_x(img), LV_SCALE_NONE);
	CHECK_EQ(lv_image_get_scale_y(img), LV_SCALE_NONE);
	CHECK_EQ(((const uint16_t *)(buf->data + h / 2 * buf->header.stride))[w / 2], colour);
	CHECK_EQ(((const uint16_t *)buf->data)[0], round ? 0 : colour);
	CHECK_EQ(((const uint16_t *)(buf->data + (h - 1) * buf->header.stride))[w - 1],
		 round ? 0 : colour);
}

/* At the end, the caller's source again, stretched to the end rectangle */
static void check_source(lv_obj_t *img, const lv_draw_buf_t *snap)
{
	lv_obj_update_layout(lv_screen_active());
	CHECK(lv_image_get_src(img) == snap);
	check_stretched(img, snap->header.w, snap->header.h);
}

/* The pixel of an RGB565 image at x, y */
static uint16_t pixel(const lv_draw_buf_t *buf, int32_t x, int32_t y);

/*
 * At the end of a zoom down: the image shows not the caller's source stretched by LVGL but the
 * source itself scaled to the end as the zoom's frames were, in its own memory, as large as the
 * image, so drawn as it is: page a's colour in the middle and, with a radius, black at the
 * corners; and no memory taken for it: from before, before the zoom, less gone than a row of it
 * takes, which the image's own styles may, the first time
 */
static void check_shrunk(lv_obj_t *img, const lv_draw_buf_t *snap, lv_obj_t *a, bool round,
			 const lv_mem_monitor_t *before)
{
	uint16_t colour = lv_color_to_u16(lv_obj_get_style_bg_color(a, 0));
	int32_t w = lv_obj_get_width(img), h = lv_obj_get_height(img);
	lv_mem_monitor_t now;

	lv_obj_update_layout(lv_screen_active());
	CHECK(lv_image_get_src(img) == snap);
	CHECK_EQ(snap->header.w, w);
	CHECK_EQ(snap->header.h, h);
	check_stretched(img, w, h);
	CHECK_EQ(pixel(snap, w / 2, h / 2), colour);
	CHECK_EQ(pixel(snap, 0, 0), round ? 0 : colour);
	CHECK_EQ(pixel(snap, w - 1, h - 1), round ? 0 : colour);
	lv_mem_monitor(&now);
	CHECK((int64_t)before->free_size - (int64_t)now.free_size < (int64_t)w * 2);
}

/*
 * A rounded zoom's image, in the zoom's box: the box in front of the screen's children, at the
 * place, clipping the image to corners of radius r, give or take a pixel per slack; the image
 * filling it, stretched
 */
static void check_rounded(lv_obj_t *img, int32_t x, int32_t y, int32_t w, int32_t h, int32_t r,
			  int32_t slack)
{
	lv_obj_t *box = lv_obj_get_parent(img);

	CHECK(box != lv_screen_active());
	if (box == lv_screen_active())
		return;
	CHECK(lv_obj_get_parent(box) == lv_screen_active());
	CHECK_EQ(lv_obj_get_index(box), (int32_t)lv_obj_get_child_count(lv_screen_active()) - 1);
	CHECK(lv_obj_get_style_clip_corner(box, 0));
	CHECK(abs(lv_obj_get_style_radius(box, 0) - r) <= LV_MAX(slack / 2, 0));
	check_place(box, x, y, w, h, slack);
	check_place(img, 0, 0, lv_obj_get_width(box), lv_obj_get_height(box), 0);
	check_stretched(img, lv_obj_get_width(lv_screen_active()),
			lv_obj_get_height(lv_screen_active()));
}

/* The pixel of an RGB565 image at x, y */
static uint16_t pixel(const lv_draw_buf_t *buf, int32_t x, int32_t y)
{
	return ((const uint16_t *)(buf->data + y * buf->header.stride))[x];
}

/*
 * The corners drawn round: with the pages hidden, the screen as drawn shows the image of a in
 * the middle of the zoom's box, and the screen, not the image, at the box's corner
 */
static void check_corner(lv_obj_t *img, lv_obj_t *a, lv_obj_t *b)
{
	bool hid[2] = { hidden(a), hidden(b) };
	lv_obj_t *box = lv_obj_get_parent(img);
	lv_draw_buf_t *shot;
	lv_area_t c;

	lv_obj_set_hidden(a, true);
	lv_obj_set_hidden(b, true);
	lv_obj_update_layout(lv_screen_active());
	lv_obj_get_coords(box, &c);
	shot = lv_snapshot_take(lv_screen_active(), LV_COLOR_FORMAT_RGB565);
	CHECK(shot != NULL);
	if (shot != NULL) {
		CHECK_EQ(pixel(shot, (c.x1 + c.x2) / 2, (c.y1 + c.y2) / 2),
			 lv_color_to_u16(lv_obj_get_style_bg_color(a, 0)));
		CHECK(pixel(shot, c.x1, c.y1) != pixel(shot, (c.x1 + c.x2) / 2, (c.y1 + c.y2) / 2));
		CHECK(pixel(shot, c.x2, c.y2) != pixel(shot, (c.x1 + c.x2) / 2, (c.y1 + c.y2) / 2));
		lv_draw_buf_destroy(shot);
	}
	if (!hid[0])
		lv_obj_set_hidden(a, false);
	if (!hid[1])
		lv_obj_set_hidden(b, false);
}

/*
 * A zoom LVGL stretches, of an image that is not RGB565: rounded, from square on the whole
 * screen to a radius of 40 on the card, the image in a box of the zoom's, in front, that has
 * its place and clips it to corners of the radius at that point; at the end the image is back
 * on the screen, in front, at the card, and nothing is left once it is gone
 */
static void check_zoom_stretched(lv_obj_t *a, lv_obj_t *b, const lv_area_t *screen,
				 const lv_area_t *card)
{
	int32_t sw = lv_area_get_width(screen), sh = lv_area_get_height(screen);
	int32_t cw = lv_area_get_width(card), ch = lv_area_get_height(card);
	lv_draw_buf_t *snap;
	lv_obj_t *img;
	lv_mem_monitor_t before, after;
	int n = s_done.n;

	gui_step();
	lv_mem_monitor(&before);
	snap = lv_snapshot_take(a, LV_COLOR_FORMAT_ARGB8888);
	CHECK(snap != NULL);
	if (snap == NULL)
		return;
	img = lv_image_create(lv_screen_active());
	lv_image_set_src(img, snap);
	CHECK(tr_zoom(img, screen, card, 0, 40, on_done, NULL) != NULL);
	CHECK(lv_image_get_src(img) == snap);
	CHECK(!lv_image_get_antialias(img));
	check_rounded(img, 0, 0, sw, sh, 0, 0);
	run_for(CONFIG_JANUS_TR_ZOOM_MS / 2);
	lv_anim_refr_now();
	check_rounded(img, card->x1 / 2, card->y1 / 2, (sw + cw) / 2, (sh + ch) / 2, 20,
		      LV_MAX(sw - cw, sh - ch) * 20 / CONFIG_JANUS_TR_ZOOM_MS + 2);
	check_corner(img, a, b);
	run_for(CONFIG_JANUS_TR_ZOOM_MS);
	CHECK(!tr_busy());
	CHECK_EQ(s_done.n, n + 1);
	CHECK(lv_obj_get_parent(img) == lv_screen_active());
	CHECK_EQ(lv_obj_get_index(img), (int32_t)lv_obj_get_child_count(lv_screen_active()) - 1);
	check_place(img, card->x1, card->y1, cw, ch, 0);
	check_stretched(img, sw, sh);
	/* And back, ended half way: the same */
	tr_zoom(img, card, screen, 40, 0, on_done, NULL);
	check_rounded(img, card->x1, card->y1, cw, ch, 40, 0);
	run_for(CONFIG_JANUS_TR_ZOOM_MS / 2);
	lv_anim_refr_now();
	tr_finish(tr_for(img));
	CHECK_EQ(s_done.n, n + 2);
	CHECK(lv_obj_get_parent(img) == lv_screen_active());
	check_place(img, 0, 0, sw, sh, 0);

	lv_obj_delete(img);
	lv_draw_buf_destroy(snap);
	gui_step();
	lv_mem_monitor(&after);
	check_released(before, after);
}

/* An RGB565 pixel of red r, green g and blue b */
#define RGB565(r, g, b) ((r) << 11 | (g) << 5 | (b))

/*
 * The zoom's scaling averages by area: a white line one pixel wide down a black picture n by n,
 * zoomed at m by m, comes out at column at of the result, and of the next, as the parts of the
 * line those cover, in sixteenths of white, white[0] and white[1], with black either side.
 * Taking the nearest pixel, at two thirds the line goes from one column in three, or stays
 * white; taking whole pixels of the picture for each, near the picture's size, where only one
 * column in fifteen covers two, it stays white.
 */
static void check_zoom_average(int32_t n, int32_t m, int32_t line, int32_t at,
			       const uint16_t white[2])
{
	lv_area_t area = { 50, 50, 50 + m - 1, 50 + m - 1 };
	lv_draw_buf_t *pic = lv_draw_buf_create(n, n, LV_COLOR_FORMAT_RGB565, 0);
	const lv_draw_buf_t *buf;
	lv_obj_t *img;

	CHECK(pic != NULL);
	if (pic == NULL)
		return;
	lv_draw_buf_clear(pic, NULL);
	for (int32_t y = 0; y < n; y++)
		((uint16_t *)(pic->data + y * pic->header.stride))[line] = 0xffff;
	img = lv_image_create(lv_screen_active());
	lv_image_set_src(img, pic);
	CHECK(tr_zoom(img, &area, &area, 0, 0, on_done, NULL) != NULL);
	buf = lv_image_get_src(img);
	CHECK(buf != pic && buf->header.w == m && buf->header.h == m);
	if (buf != pic && buf->header.w == m && buf->header.h == m) {
		for (int32_t y = 0; y < m; y += m / 4) {
			CHECK_EQ(pixel(buf, at - 1, y), 0);
			CHECK_EQ(pixel(buf, at, y), white[0]);
			CHECK_EQ(pixel(buf, at + 1, y), white[1]);
			CHECK_EQ(pixel(buf, at + 2, y), 0);
		}
	}
	tr_finish(tr_for(img));
	lv_obj_delete(img);
	lv_draw_buf_destroy(pic);
}

/*
 * The zoom, of an RGB565 image of page a, shown, from the whole screen to a card in the middle,
 * as the face picker's, and back: its place at the start, half way and at the end, the image
 * scaled to it in the zoom's own buffer, the caller's source again at the end, and nothing left
 * of either once the image is gone
 */
static void check_zoom(lv_obj_t *a, lv_obj_t *b)
{
	int32_t sw = lv_obj_get_width(lv_screen_active());
	int32_t sh = lv_obj_get_height(lv_screen_active());
	/* The face picker's card, 270 by 326 on the watch's 410 by 494, on the test's screen */
	int32_t cw = sw * 270 / 410, ch = sh * 326 / 494;
	lv_area_t screen = { 0, 0, sw - 1, sh - 1 };
	lv_area_t card = { (sw - cw) / 2, (sh - ch) / 2, (sw - cw) / 2 + cw - 1,
			   (sh - ch) / 2 + ch - 1 };
	lv_area_t empty = { 10, 10, 9, 20 };
	lv_draw_buf_t *snap;
	lv_obj_t *img;
	lv_mem_monitor_t before, after, zoom_before;
	struct tr_run *r;
	uint32_t t0;
	int n = s_done.n;

	CHECK(!hidden(a));
	gui_step();
	lv_mem_monitor(&before);
	snap = lv_snapshot_take(a, LV_COLOR_FORMAT_RGB565);
	CHECK(snap != NULL);
	if (snap == NULL)
		return;
	img = lv_image_create(lv_screen_active());
	lv_image_set_src(img, snap);
	lv_obj_set_clickable(img, true);
	lv_obj_set_hidden(img, true);
	CHECK(tr_zoom(NULL, &screen, &card, 0, 0, on_done, NULL) == NULL);
	CHECK(tr_zoom(img, NULL, &card, 0, 0, on_done, NULL) == NULL);
	CHECK(tr_zoom(img, &screen, NULL, 0, 0, on_done, NULL) == NULL);
	CHECK(tr_zoom(img, &screen, &card, -1, 0, on_done, NULL) == NULL);
	CHECK(tr_zoom(img, &screen, &card, 0, -1, on_done, NULL) == NULL);
	CHECK(tr_zoom(img, &screen, &empty, 0, 0, on_done, NULL) == NULL);
	CHECK(!tr_busy());
	CHECK(hidden(img));

	/* At the start: the whole screen, in front, shown, taking no input */
	lv_mem_monitor(&zoom_before);
	t0 = osal_time_ms();
	r = tr_zoom(img, &screen, &card, 0, 0, on_done, &s_done);
	CHECK(r != NULL && tr_busy());
	CHECK(!hidden(img));
	CHECK(!lv_obj_is_clickable(img));
	CHECK_EQ(lv_obj_get_index(img), (int32_t)lv_obj_get_child_count(lv_screen_active()) - 1);
	check_place(img, 0, 0, sw, sh, 0);
	check_scaled(img, snap, a, false);
	/* Nothing a finger does moves it */
	tr_drag(r, TR_ONE / 2);
	tr_release(r, false);
	check_place(img, 0, 0, sw, sh, 0);

	/* Half way, about half way between the two, give or take 20 ms of the zoom */
	run_for(CONFIG_JANUS_TR_ZOOM_MS / 2);
	lv_anim_refr_now();
	CHECK(tr_busy());
	CHECK_EQ(s_done.n, n);
	check_place(img, card.x1 / 2, card.y1 / 2, (sw + cw) / 2, (sh + ch) / 2,
		    LV_MAX(sw - cw, sh - ch) * 20 / CONFIG_JANUS_TR_ZOOM_MS + 2);
	check_scaled(img, snap, a, false);

	/* At the end: the card, still shown for the caller to put the page under it */
	while (tr_busy() && osal_time_ms() - t0 < 2 * CONFIG_JANUS_TR_ZOOM_MS)
		run_for(5);
	CHECK(!tr_busy());
	CHECK(osal_time_ms() - t0 >= CONFIG_JANUS_TR_ZOOM_MS);
	CHECK(osal_time_ms() - t0 <= CONFIG_JANUS_TR_ZOOM_MS + 40);
	CHECK_EQ(s_done.n, n + 1);
	CHECK(s_done.completed);
	CHECK(s_done.user == &s_done);
	CHECK(!hidden(img));
	check_place(img, card.x1, card.y1, cw, ch, 0);
	check_shrunk(img, snap, a, false, &zoom_before);
	gui_step();

	/*
	 * Return to full screen from the current card size. Finishing the transition
	 * keeps the image there because it has no destination to return to.
	 */
	tr_zoom(img, &card, &screen, 0, 0, on_done, NULL);
	check_place(img, card.x1, card.y1, cw, ch, 0);
	check_scaled(img, snap, a, false);
	run_for(CONFIG_JANUS_TR_ZOOM_MS / 2);
	lv_anim_refr_now();
	tr_finish(tr_for(img));
	CHECK(!tr_busy());
	CHECK_EQ(s_done.n, n + 2);
	CHECK(s_done.completed);
	check_place(img, 0, 0, sw, sh, 0);
	check_source(img, snap);

	/*
	 * Rounded, of a new picture of the whole screen, from square on the whole screen to a
	 * radius of 40 on the card: no box, the corners black in the zoom's buffer; at the end the
	 * picture scaled so, at the card
	 */
	lv_draw_buf_destroy(snap);
	snap = lv_snapshot_take(a, LV_COLOR_FORMAT_RGB565);
	CHECK(snap != NULL);
	if (snap == NULL)
		return;
	lv_image_set_src(img, snap);
	lv_mem_monitor(&zoom_before);
	r = tr_zoom(img, &screen, &card, 0, 40, on_done, NULL);
	CHECK(r != NULL);
	check_scaled(img, snap, a, false);
	run_for(CONFIG_JANUS_TR_ZOOM_MS / 2);
	lv_anim_refr_now();
	check_place(img, card.x1 / 2, card.y1 / 2, (sw + cw) / 2, (sh + ch) / 2,
		    LV_MAX(sw - cw, sh - ch) * 20 / CONFIG_JANUS_TR_ZOOM_MS + 2);
	check_scaled(img, snap, a, true);
	run_for(CONFIG_JANUS_TR_ZOOM_MS);
	CHECK(!tr_busy());
	CHECK_EQ(s_done.n, n + 3);
	CHECK_EQ(lv_obj_get_index(img), (int32_t)lv_obj_get_child_count(lv_screen_active()) - 1);
	check_place(img, card.x1, card.y1, cw, ch, 0);
	check_shrunk(img, snap, a, true, &zoom_before);
	n++;

	/* A slide and zoom coexist. Replacing the zoom leaves the slide untouched. */
	r = tr_zoom(img, &screen, &card, 0, 0, on_done, NULL);
	CHECK(tr_start(b, a, TR_FROM_RIGHT, 0, on_done, NULL) != NULL);
	CHECK_EQ(s_done.n, n + 2);
	CHECK(tr_for(img) == r);
	CHECK(tr_for(a) != NULL && tr_for(a) != r);
	tr_finish(r);
	CHECK_EQ(s_done.n, n + 3);
	CHECK(tr_for(a) != NULL);
	check_place(img, card.x1, card.y1, cw, ch, 0);
	CHECK(tr_zoom(img, &card, &screen, 0, 0, on_done, NULL) != NULL);
	CHECK_EQ(s_done.n, n + 3);
	CHECK(tr_fade(a, img, on_done, NULL) != NULL);
	CHECK_EQ(s_done.n, n + 5);
	tr_finish(tr_for(img));
	CHECK_EQ(s_done.n, n + 6);
	CHECK(!hidden(a) && hidden(img));

	/* Nothing kept once the image is gone, counted as for the fade */
	lv_obj_delete(img);
	lv_draw_buf_destroy(snap);
	gui_step();
	lv_mem_monitor(&after);
	check_released(before, after);

	check_zoom_stretched(a, b, &screen, &card);
	/* 152 of 300 at 200: column 101 covers 151.5 to 153, 11 sixteenths of it the line */
	check_zoom_average(300, 200, 152, 101, (const uint16_t[]){ RGB565(21, 43, 21), 0 });
	/* 145 of 300 at 280, 1.07 a column: 11 sixteenths of column 135, 4 of 136 */
	check_zoom_average(300, 280, 145, 135,
			   (const uint16_t[]){ RGB565(21, 43, 21), RGB565(8, 16, 8) });
}

static void draw_clipped(lv_event_t *e)
{
	lv_area_t a = { -2, 2, 5, 9 };
	struct gui_transform t = { .bounds = a, .radius = 3, .opacity = 255 };
	gui_snapshot_draw(lv_event_get_layer(e), lv_event_get_user_data(e), &t);
}

static void draw_disc(lv_event_t *e)
{
	struct gui_transform t = {
		.bounds = { 2, 0, 13, 15 }, .circular = true, .radius = 6, .opacity = 255
	};
	lv_area_t corner = { 2, 2, 3, 3 }, center = { 6, 6, 9, 9 };
	CHECK(!gui_transform_covers(&t, &corner));
	CHECK(gui_transform_covers(&t, &center));
	gui_snapshot_draw(lv_event_get_layer(e), lv_event_get_user_data(e), &t);
}

struct fade_case {
	lv_draw_buf_t *src;
	struct gui_transform t;
};

static void draw_fading(lv_event_t *e)
{
	struct fade_case *c = lv_event_get_user_data(e);

	gui_snapshot_draw(lv_event_get_layer(e), c->src, &c->t);
}

/* Use rational centers independent of the sampler. Include odd widths,
 * fractional steps, exact ties, an offscreen edge and a wide destination. */
static void check_fading(void)
{
	static const int sizes[][4] = { { 15, 13, 10, 8 }, { 15, 13, 14, 10 }, { 10, 8, 3, 5 },
					{ 45, 7, 519, 9 }, { 410, 8, 409, 8 }, { 8, 494, 8, 493 },
					{ 17, 8, 17, 9 },  { 15, 13, 1, 5 },   { 9, 15, 9, 6 } };
	static const lv_opa_t alpha[] = { 0, 3, 4, 64, 128, 238, 251, 252, 254, 255 };
	struct fade_case c = { 0 };
	lv_obj_t *obj = lv_obj_create(lv_screen_active());

	lv_obj_remove_style_all(obj);
	lv_obj_set_style_bg_color(obj, lv_color_white(), 0);
	lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
	lv_obj_add_event_cb(obj, draw_fading, LV_EVENT_DRAW_MAIN, &c);
	for (unsigned i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
		int sw = sizes[i][0], sh = sizes[i][1], w = sizes[i][2], h = sizes[i][3];
		int left = w > 3 ? -2 : 1;

		c.src = lv_draw_buf_create(sw, sh, LV_COLOR_FORMAT_RGB565, 0);
		CHECK(c.src != NULL);
		if (!c.src)
			break;
		for (int y = 0; y < sh; y++) {
			uint16_t *row = (uint16_t *)(c.src->data + y * c.src->header.stride);

			for (int x = 0; x < sw; x++)
				row[x] = (uint16_t)((y * sw + x) * 7919);
		}
		lv_obj_set_size(obj, w + 2, h + 4);
		c.t.bounds = (lv_area_t){ left, 2, left + w - 1, h + 1 };
		for (unsigned j = 0; j < sizeof(alpha) / sizeof(alpha[0]); j++) {
			lv_draw_buf_t *out;
			unsigned wrong = 0;

			c.t.opacity = alpha[j];
			out = lv_snapshot_take(obj, LV_COLOR_FORMAT_RGB565);
			CHECK(out != NULL);
			if (!out)
				break;
			for (int y = 0; y < h + 4; y++) {
				for (int x = 0; x < w + 2; x++) {
					uint16_t expected = 0xffff;

					if (x >= left && x < left + w && y >= 2 && y < 2 + h) {
						int sx = (2 * (x - left) + 1) * sw / (2 * w);
						int sy = (2 * (y - 2) + 1) * sh / (2 * h);
						uint16_t fg = pixel(c.src, sx, sy);

						expected =
							lv_color_16_16_mix(fg, expected, alpha[j]);
					}
					wrong += pixel(out, x, y) != expected;
				}
			}
			CHECK_EQ(wrong, 0);
			lv_draw_buf_destroy(out);
		}
		lv_draw_buf_destroy(c.src);
	}
	lv_obj_delete(obj);
}

/* What is drawn below the last column and row of a magnified picture stays below them, although all
 * the tasks wait until the layer is finished and nothing else of the picture is in the clip */
static void check_picture_order(void)
{
	static uint16_t pixels[40 * 40];
	lv_draw_buf_t *pic = lv_draw_buf_create(4, 4, LV_COLOR_FORMAT_RGB565, 0);
	lv_obj_t *canvas = lv_canvas_create(lv_screen_active());
	struct gui_transform to = { .bounds = { 2, 2, 33, 33 }, .opacity = 255 };
	static const lv_area_t clips[] = { { 33, 0, 39, 39 },
					   { 0, 33, 39, 39 },
					   { 33, 33, 33, 33 } };

	CHECK(pic != NULL);
	if (!pic)
		return;
	memset(pic->data, 0xff, pic->data_size);
	lv_canvas_set_buffer(canvas, pixels, 40, 40, LV_COLOR_FORMAT_RGB565);
	for (unsigned i = 0; i < sizeof(clips) / sizeof(clips[0]); i++) {
		lv_draw_fill_dsc_t ground;
		lv_layer_t layer;
		unsigned white = 0;

		memset(pixels, 0x55, sizeof(pixels));
		lv_canvas_init_layer(canvas, &layer);
		layer._clip_area = clips[i];
		lv_draw_fill_dsc_init(&ground);
		ground.color = lv_color_black();
		lv_draw_fill(&layer, &ground, &clips[i]);
		gui_snapshot_draw(&layer, pic, &to);
		lv_canvas_finish_layer(canvas, &layer);
		for (unsigned j = 0; j < 40 * 40; j++)
			white += pixels[j] == 0xffff;
		CHECK_EQ(white, i == 2 ? 1 : 32);
	}
	lv_obj_delete(canvas);
	lv_draw_buf_destroy(pic);
}

static void check_clipped(void)
{
	lv_draw_buf_t *pic = lv_draw_buf_create(16, 16, LV_COLOR_FORMAT_RGB565, 0), *out;
	lv_obj_t *obj;
	CHECK(pic != NULL);
	if (!pic)
		return;
	for (unsigned y = 0; y < 16; y++)
		for (unsigned x = 0; x < 16; x++)
			((uint16_t *)(pic->data + y * pic->header.stride))[x] = y * 16 + x;
	obj = lv_obj_create(lv_screen_active());
	lv_obj_remove_style_all(obj);
	lv_obj_set_size(obj, 16, 16);
	lv_obj_set_style_bg_color(obj, lv_color_black(), 0);
	lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
	lv_obj_add_event_cb(obj, draw_clipped, LV_EVENT_DRAW_MAIN, pic);
	out = lv_snapshot_take(obj, LV_COLOR_FORMAT_RGB565);
	CHECK(out != NULL);
	if (out) {
		CHECK_EQ(pixel(out, 0, 5), 7 * 16 + 5);
		CHECK_EQ(pixel(out, 5, 5), 7 * 16 + 15);
		CHECK_EQ(pixel(out, 6, 5), 0);
		CHECK_EQ(pixel(out, 5, 2), 0);
		CHECK_EQ(pixel(out, 3, 10), 0);
		lv_draw_buf_destroy(out);
	}
	lv_obj_delete(obj);
	obj = lv_obj_create(lv_screen_active());
	lv_obj_remove_style_all(obj);
	lv_obj_set_size(obj, 16, 16);
	lv_obj_set_style_bg_color(obj, lv_color_black(), 0);
	lv_obj_set_style_bg_opa(obj, 255, 0);
	lv_obj_add_event_cb(obj, draw_disc, LV_EVENT_DRAW_MAIN, pic);
	out = lv_snapshot_take(obj, LV_COLOR_FORMAT_RGB565);
	CHECK(out != NULL);
	if (out) {
		CHECK_EQ(pixel(out, 8, 1), 0);
		CHECK_EQ(pixel(out, 8, 14), 0);
		CHECK_EQ(pixel(out, 2, 2), 0);
		CHECK(pixel(out, 8, 2) != 0);
		CHECK(pixel(out, 2, 8) != 0);
		CHECK(pixel(out, 13, 8) != 0);
		lv_draw_buf_destroy(out);
	}
	lv_obj_delete(obj);
	lv_draw_buf_destroy(pic);
}

static void counted(lv_layer_t *layer, const struct gui_transform *to, void *user)
{
	unsigned *count = user;
	(void)layer;
	(void)to;
	(*count)++;
}

/* Exhaust the compositor's handle table with tiny surfaces. A pending
 * foreground allocation must displace the spare before giving up. */
static void check_spare(void)
{
	lv_obj_t *obj = lv_obj_create(lv_screen_active());
	gui_surface_t ids[16] = { 0 };
	gui_surface_t spare;
	size_t before = gui_surface_bytes();
	unsigned count = 0;

	lv_obj_remove_style_all(obj);
	lv_obj_set_size(obj, 8, 8);
	spare = gui_capture(obj, LV_COLOR_FORMAT_RGB565);
	CHECK(gui_surface_offer(spare));
	gui_surface_put(spare);
	while (count < 16) {
		gui_surface_t id = gui_capture(obj, LV_COLOR_FORMAT_RGB565);
		if (!id)
			break;
		ids[count++] = id;
	}
	CHECK(count > 0 && count < 16);
	CHECK(!gui_surface_image(spare));
	CHECK(!gui_surface_take(spare));
	for (unsigned i = 0; i < count; i++) {
		CHECK(gui_surface_image(ids[i]) != NULL);
		gui_surface_put(ids[i]);
	}
	CHECK_EQ(gui_surface_bytes(), before);
	lv_obj_delete(obj);
}

/* In little-endian memory the pointer slot starts with 0x10. A destructor
 * passing that slot to the image cache would read it as an invalid header.
 * The descriptor itself must survive destruction of the borrowing canvas. */
static void check_canvas_release(void)
{
	_Alignas(256) static struct {
		uint8_t pad[16];
		lv_draw_buf_t image;
	} state;
	_Alignas(32) static uint16_t pixels[16 * 16];
	lv_obj_t *canvas = lv_canvas_create(lv_screen_active());

	CHECK_EQ((uintptr_t)&state.image & 0xff, 16);
	CHECK_EQ(lv_draw_buf_init(&state.image, 16, 16, LV_COLOR_FORMAT_RGB565, 32, pixels,
				  sizeof(pixels)),
		 LV_RESULT_OK);
	lv_canvas_set_draw_buf(canvas, &state.image);
	loader_capture_begin();
	lv_obj_delete(canvas);
	CHECK_EQ(loader_capture_end(), 0);
	CHECK_EQ(state.image.header.magic, LV_IMAGE_HEADER_MAGIC);
	CHECK(state.image.data == (uint8_t *)pixels);
}

static void check_scene(lv_obj_t *obj)
{
	struct gui_scene scene = { 0 };
	struct gui_transform to = { .opacity = 255, .bounds = { 1, 2, 12, 13 } };
	lv_layer_t layer = { ._clip_area = { 1, 2, 12, 13 } };
	gui_surface_t id;
	unsigned count = 0;
	size_t begin = gui_surface_bytes();
	bool was_hidden = hidden(obj);

	lv_obj_set_hidden(obj, false);
	id = gui_capture(obj, LV_COLOR_FORMAT_RGB565);
	if (was_hidden)
		lv_obj_set_hidden(obj, true);
	CHECK(id);
	if (!id)
		return;
	CHECK(gui_surface_bytes() > begin);
	{
		struct gui_capture_job job = { 0 };
		gui_surface_t banded;
		size_t held = gui_surface_bytes();
		int rc;
		CHECK_EQ(gui_capture_step(&job, obj, 11, &banded), 0);
		CHECK_EQ(banded, 0);
		gui_capture_cancel(&job);
		CHECK_EQ(gui_surface_bytes(), held);
		do {
			rc = gui_capture_step(&job, obj, 37, &banded);
		} while (rc == 0);
		CHECK_EQ(rc, 1);
		if (banded) {
			const lv_draw_buf_t *expected = gui_surface_image(id);
			CHECK(!memcmp(gui_surface_image(banded)->data, expected->data,
				      expected->data_size));
			CHECK(!gui_surface_offer(0));
			CHECK(gui_surface_offer(id));
			CHECK(gui_surface_offer(banded));
			gui_surface_put(banded);
			CHECK(!gui_surface_take(id));
			CHECK(gui_surface_image(banded) != NULL);
			CHECK_EQ(gui_surface_take(banded), banded);
			CHECK(!gui_surface_take(banded));
			gui_surface_put(banded);
			CHECK(!gui_surface_image(banded));
		}
		CHECK_EQ(gui_surface_bytes(), held);
	}
	CHECK(!gui_surface_hold(0));
	CHECK(gui_scene_live(&scene, 0, counted, &count));
	CHECK(gui_scene_snapshot(&scene, 1, id));
	CHECK(!gui_scene_snapshot(&scene, GUI_SCENE_PLANES, id));
	gui_surface_put(id);
	CHECK(gui_surface_image(id) != NULL);
	CHECK(gui_scene_move(&scene, 0, &to));
	CHECK(gui_scene_move(&scene, 1, &to));
	CHECK(gui_scene_invalidate(&scene, obj));
	CHECK(!gui_scene_invalidate(&scene, obj));
	CHECK(gui_scene_move(&scene, 1, &to));
	CHECK(!scene.damaged);
	/* The front image covers the live painter. Clip it out for the next pass. */
	to.bounds = (lv_area_t){ 13, 2, 24, 13 };
	CHECK(gui_scene_move(&scene, 1, &to));
	CHECK_EQ(scene.dirty.x1, 1);
	CHECK_EQ(scene.dirty.x2, 24);
	gui_scene_draw(&scene, &layer);
	CHECK_EQ(count, 1);
	to.bounds = (lv_area_t){ 1, 2, 12, 13 };
	CHECK(gui_scene_move(&scene, 1, &to));
	/* Supply a real target for the covering snapshot. */
	{
		lv_obj_t *canvas = lv_canvas_create(lv_screen_active());
		static uint16_t pixels[16 * 16];
		lv_canvas_set_buffer(canvas, pixels, 16, 16, LV_COLOR_FORMAT_RGB565);
		lv_canvas_init_layer(canvas, &layer);
		gui_scene_draw(&scene, &layer);
		lv_canvas_finish_layer(canvas, &layer);
		CHECK_EQ(count, 1);
		to.opacity = 127;
		CHECK(gui_scene_move(&scene, 1, &to));
		lv_canvas_init_layer(canvas, &layer);
		gui_scene_draw(&scene, &layer);
		lv_canvas_finish_layer(canvas, &layer);
		CHECK_EQ(count, 2);
		lv_obj_delete(canvas);
	}
	gui_scene_clear(&scene);
	gui_scene_clear(&scene);
	CHECK(!gui_surface_hold(id));
	CHECK(gui_surface_image(id) == NULL);
	CHECK_EQ(gui_surface_bytes(), begin);
}

/* The pixels of a 16 by 16 canvas that a backdrop behind the scene is not drawn on */
static unsigned left_out(const struct gui_scene *scene, lv_area_t *where)
{
	lv_obj_t *canvas = lv_canvas_create(lv_screen_active());
	static uint16_t pixels[16 * 16];
	lv_layer_t layer;
	unsigned n = 0;

	for (unsigned i = 0; i < 16 * 16; i++)
		pixels[i] = 0x1234;
	lv_canvas_set_buffer(canvas, pixels, 16, 16, LV_COLOR_FORMAT_RGB565);
	lv_canvas_init_layer(canvas, &layer);
	gui_scene_backdrop(scene, &layer, lv_color_white());
	lv_canvas_finish_layer(canvas, &layer);
	*where = (lv_area_t){ 16, 16, -1, -1 };
	for (int y = 0; y < 16; y++) {
		for (int x = 0; x < 16; x++) {
			if (pixels[y * 16 + x] == 0xffff)
				continue;
			CHECK_EQ(pixels[y * 16 + x], 0x1234);
			where->x1 = LV_MIN(where->x1, x);
			where->y1 = LV_MIN(where->y1, y);
			where->x2 = LV_MAX(where->x2, x);
			where->y2 = LV_MAX(where->y2, y);
			n++;
		}
	}
	lv_obj_delete(canvas);
	return n;
}

/* A backdrop goes everywhere but below a picture that hides it; and a plane that shows a picture
 * paints itself again without a redraw */
static void check_backdrop(void)
{
	static const struct {
		struct gui_transform to;
		lv_area_t out;
	} cases[] = {
		{ { .bounds = { 3, 4, 9, 11 }, .opacity = 255 }, { 3, 4, 9, 11 } },
		{ { .bounds = { -4, 5, 7, 40 }, .opacity = 255 }, { 0, 5, 7, 15 } },
		{ { .bounds = { 0, 0, 15, 15 }, .opacity = 255 }, { 0, 0, 15, 15 } },
		{ { .bounds = { -8, -8, 23, 23 }, .radius = 8, .opacity = 255 }, { 0, 0, 15, 15 } },
		{ { .bounds = { -8, -8, 23, 23 }, .radius = 16, .circular = true, .opacity = 255 },
		  { 0, 0, 15, 15 } },
		{ { .bounds = { -8, -8, 23, 23 }, .radius = 10, .circular = true, .opacity = 255 },
		  { 16, 16, -1, -1 } },
		{ { .bounds = { 20, 0, 30, 15 }, .opacity = 255 }, { 16, 16, -1, -1 } },
		{ { .bounds = { 0, 0, 15, 15 }, .opacity = 254 }, { 16, 16, -1, -1 } },
		{ { .bounds = { 0, 0, 15, 15 }, .radius = 3, .opacity = 255 }, { 16, 16, -1, -1 } },
		{ { .bounds = { 0, 0, 15, 15 }, .angle = 10, .opacity = 255 }, { 16, 16, -1, -1 } },
	};
	struct gui_scene scene = { 0 };
	lv_obj_t *obj = lv_obj_create(lv_screen_active());
	size_t before = gui_surface_bytes();
	lv_layer_t layer = { ._clip_area = { 0, 0, 15, 15 } };
	lv_area_t where;
	unsigned count = 0;
	gui_surface_t id;

	CHECK_EQ(left_out(&scene, &where), 0);
	lv_obj_remove_style_all(obj);
	lv_obj_set_size(obj, 16, 16);
	id = gui_capture(obj, LV_COLOR_FORMAT_RGB565);
	CHECK(gui_scene_snapshot(&scene, 1, id));
	gui_surface_put(id);
	for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		const lv_area_t *out = &cases[i].out;
		unsigned size = out->x2 < out->x1 ? 0 : lv_area_get_size(out);

		CHECK(gui_scene_move(&scene, 1, &cases[i].to));
		CHECK_EQ(left_out(&scene, &where), size);
		CHECK(!memcmp(&where, out, sizeof(where)));
	}
	/* Only a picture hides it: a painter may leave some of its area out */
	CHECK(gui_scene_move(&scene, 1, &cases[2].to));
	CHECK(gui_scene_invalidate(&scene, obj));
	CHECK(gui_surface_bytes() > before);
	CHECK(!gui_scene_thaw(&scene, GUI_SCENE_PLANES, counted, &count));
	CHECK(!gui_scene_thaw(&scene, 1, NULL, NULL));
	CHECK(gui_surface_bytes() > before);
	CHECK(gui_scene_thaw(&scene, 1, counted, &count));
	CHECK(!scene.damaged);
	CHECK_EQ(gui_surface_bytes(), before);
	CHECK_EQ(left_out(&scene, &where), 0);
	gui_scene_draw(&scene, &layer);
	CHECK_EQ(count, 1);
	CHECK(!memcmp(&scene.planes[1].transform, &cases[2].to, sizeof(cases[2].to)));
	gui_scene_clear(&scene);
	lv_obj_delete(obj);
}

/* Bands in ordinary memory, whose copies are made only when waited for: what is composed too
 * early into the band being copied, or not waited for, is seen in the picture */
static struct {
	uint32_t memory[512];
	size_t size;
	uint16_t *to;
	const uint16_t *from;
	unsigned to_stride, from_stride, width, height;
	/* Opened, copies started; the copies to refuse and to break half-way, from 1, 0 for none */
	unsigned opened, copies, refuse, fail;
	/* Copies started that darken, and by how much the one under way does */
	unsigned dimmed, light;
	bool pending;
} band;

/* So many 32nds of a pixel's light */
static uint16_t darker(uint16_t px, unsigned light)
{
	return (uint16_t)(((px >> 11) * light / 32) << 11 | ((px >> 5 & 63) * light / 32) << 5 |
			  (px & 31) * light / 32);
}

static void *band_open(const lv_draw_buf_t *to, size_t *size)
{
	CHECK(to && to->header.cf == LV_COLOR_FORMAT_RGB565);
	CHECK(!band.pending);
	band.opened++;
	*size = band.size;
	return band.size ? band.memory : NULL;
}

static int band_copy(uint16_t *to, unsigned to_stride, const uint16_t *from, unsigned from_stride,
		     unsigned width, unsigned height)
{
	CHECK(!band.pending);
	CHECK((const uint8_t *)from >= (const uint8_t *)band.memory);
	CHECK((const uint8_t *)(from + from_stride * height) <=
	      (const uint8_t *)band.memory + band.size);
	if (++band.copies == band.refuse)
		return -1;
	band.to = to;
	band.to_stride = to_stride;
	band.from = from;
	band.from_stride = from_stride;
	band.width = width;
	band.height = height;
	band.light = 32;
	band.pending = true;
	return 0;
}

static int band_dim(uint16_t *to, unsigned to_stride, const uint16_t *from, unsigned from_stride,
		    unsigned width, unsigned height, unsigned light)
{
	int rc = band_copy(to, to_stride, from, from_stride, width, height);

	CHECK(light > 0 && light < 32);
	band.dimmed++;
	band.light = light;
	return rc;
}

static int band_wait(void)
{
	bool broken = band.copies == band.fail;

	CHECK(band.pending);
	band.pending = false;
	for (unsigned y = 0; y < band.height; y++)
		for (unsigned x = 0; x < band.width; x++)
			band.to[y * band.to_stride + x] =
				broken ? 0xdead :
					 darker(band.from[y * band.from_stride + x], band.light);
	return broken ? -1 : 0;
}

#define COMPOSED_W 61
#define COMPOSED_H 47

struct listed {
	struct gui_tile tiles[GUI_SCENE_TILES + 1];
	unsigned count, painted, listings;
	bool other;
};

static void paint_listed(lv_layer_t *layer, const struct gui_transform *view, void *user)
{
	struct listed *l = user;

	(void)view;
	l->painted++;
	for (unsigned i = 0; i < l->count; i++)
		gui_snapshot_draw(layer, l->tiles[i].src, &l->tiles[i].to);
}

static int list_listed(struct gui_tile *out, unsigned max, const lv_area_t *clip,
		       const struct gui_transform *view, void *user)
{
	struct listed *l = user;

	CHECK(clip->x1 <= clip->x2 && clip->y1 <= clip->y2);
	CHECK(view->opacity > 0);
	l->listings++;
	if (l->other || l->count > max)
		return -1;
	memcpy(out, l->tiles, l->count * sizeof(*out));
	return l->count;
}

/* The scene on a plain ground, in the clip only, by plane or in one pass */
static void draw_on(lv_color_t ground, lv_obj_t *canvas, uint16_t *pixels,
		    const struct gui_scene *scene, const lv_area_t *clip, bool one_pass)
{
	lv_layer_t layer;

	for (unsigned i = 0; i < COMPOSED_W * COMPOSED_H; i++)
		pixels[i] = 0x1234;
	lv_canvas_set_buffer(canvas, pixels, COMPOSED_W, COMPOSED_H, LV_COLOR_FORMAT_RGB565);
	lv_canvas_init_layer(canvas, &layer);
	layer._clip_area = *clip;
	if (one_pass) {
		gui_scene_compose(scene, &layer, ground);
	} else {
		gui_scene_backdrop(scene, &layer, ground);
		gui_scene_draw(scene, &layer);
	}
	lv_canvas_finish_layer(canvas, &layer);
}

static void draw_composed(lv_obj_t *canvas, uint16_t *pixels, const struct gui_scene *scene,
			  const lv_area_t *clip, bool one_pass)
{
	draw_on(lv_color_hex(0x204060), canvas, pixels, scene, clip, one_pass);
}

static unsigned roll(uint32_t *seed, unsigned range)
{
	*seed = *seed * 1664525U + 1013904223U;
	return (*seed >> 8) % range;
}

/* One pass over a scene leaves the same pixels as its planes one by one: at any place, size, clip,
 * opacity and shape of the pictures, in bands of any height, and when a copy fails */
static void check_composed(void)
{
	static const struct gui_bands with = { band_open, band_copy, band_wait, band_dim };
	static uint16_t plain[COMPOSED_W * COMPOSED_H], once[COMPOSED_W * COMPOSED_H];
	static struct listed l;
	struct gui_scene scene = { 0 };
	struct gui_transform all = { .bounds = { 0, 0, COMPOSED_W - 1, COMPOSED_H - 1 },
				     .opacity = LV_OPA_COVER };
	lv_area_t whole = all.bounds;
	lv_obj_t *obj = lv_obj_create(lv_screen_active()), *canvas;
	lv_draw_buf_t *src = lv_draw_buf_create(23, 19, LV_COLOR_FORMAT_RGB565, 0);
	gui_surface_t id;
	uint32_t seed = 11;

	CHECK(src != NULL);
	if (!src)
		return;
	for (int y = 0; y < 19; y++)
		for (int x = 0; x < 23; x++)
			((uint16_t *)(src->data + y * src->header.stride))[x] =
				(uint16_t)((y * 23 + x) * 7919);
	lv_obj_remove_style_all(obj);
	lv_obj_set_size(obj, 40, 30);
	lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
	lv_obj_set_style_bg_color(obj, lv_color_hex(0xff8020), 0);
	lv_obj_set_style_bg_grad_color(obj, lv_color_hex(0x1040ff), 0);
	lv_obj_set_style_bg_grad_dir(obj, LV_GRAD_DIR_HOR, 0);
	lv_obj_update_layout(obj);
	id = gui_capture(obj, LV_COLOR_FORMAT_RGB565);
	CHECK(id != 0);
	canvas = lv_canvas_create(lv_screen_active());
	CHECK(!gui_scene_tiles(&scene, 0, list_listed));
	CHECK(!gui_scene_tiles(&scene, GUI_SCENE_PLANES, list_listed));
	CHECK(gui_scene_live(&scene, 0, paint_listed, &l));
	CHECK(gui_scene_tiles(&scene, 0, list_listed));
	CHECK(gui_scene_move(&scene, 0, &all));
	gui_scene_bands(&with);
	for (unsigned round = 0; round < 400; round++) {
		struct gui_transform top = { .opacity = LV_OPA_COVER };
		lv_area_t clip = whole;
		unsigned rows;

		l.count = roll(&seed, 9);
		for (unsigned i = 0; i < l.count; i++) {
			int w = 1 + roll(&seed, 40), h = 1 + roll(&seed, 40);
			int x = (int)roll(&seed, 80) - 20, y = (int)roll(&seed, 70) - 20;
			struct gui_transform t = { .bounds = { x, y, x + w - 1, y + h - 1 },
						   .opacity = 255 };

			/* LVGL blends a picture at its own size itself, a little differently */
			if (roll(&seed, 3) == 0 && w != 23)
				t.opacity = roll(&seed, 256);
			if (roll(&seed, 2))
				t.radius = 1 + roll(&seed, 24);
			t.circular = t.radius && roll(&seed, 2);
			l.tiles[i] = (struct gui_tile){ src, t };
		}
		gui_scene_remove(&scene, 1);
		if (roll(&seed, 2)) {
			int w = 1 + roll(&seed, 90), h = 1 + roll(&seed, 70);

			top.bounds.x1 = (int)roll(&seed, 40) - 20;
			top.bounds.y1 = (int)roll(&seed, 30) - 15;
			top.bounds.x2 = top.bounds.x1 + w - 1;
			top.bounds.y2 = top.bounds.y1 + h - 1;
			top.radius = roll(&seed, 2) ? 1 + roll(&seed, 50) : 0;
			top.circular = top.radius && roll(&seed, 2);
			CHECK(gui_scene_snapshot(&scene, 1, id));
			CHECK(gui_scene_move(&scene, 1, &top));
		}
		if (roll(&seed, 2)) {
			clip.x1 = roll(&seed, COMPOSED_W);
			clip.y1 = roll(&seed, COMPOSED_H);
			clip.x2 = clip.x1 + roll(&seed, COMPOSED_W - clip.x1);
			clip.y2 = clip.y1 + roll(&seed, COMPOSED_H - clip.y1);
		}
		/* From no memory, over too little for two rows, to several rows a band */
		band.size = roll(&seed, 4) ? 4 * (1 + roll(&seed, 512)) : 0;
		band.opened = band.copies = 0;
		band.refuse = roll(&seed, 4) ? 0 : 1 + roll(&seed, 6);
		band.fail = roll(&seed, 4) ? 0 : 1 + roll(&seed, 6);
		draw_composed(canvas, plain, &scene, &clip, false);
		CHECK_EQ(band.opened, 0);
		l.painted = l.listings = 0;
		draw_composed(canvas, once, &scene, &clip, true);
		CHECK(!band.pending);
		/* The round that differs */
		CHECK_EQ(memcmp(plain, once, sizeof(plain)) ? (int)round : -1, -1);
		CHECK(band.opened <= 1);
		CHECK(!band.opened || !l.painted);
		rows = band.size / 2 / LV_ALIGN_UP(lv_area_get_width(&clip) * 2, 4);
		if (band.opened)
			CHECK_EQ(band.copies,
				 rows ? (lv_area_get_height(&clip) + rows - 1) / rows : 0);
	}
	band.size = sizeof(band.memory);
	band.refuse = band.fail = band.opened = 0;
	gui_scene_remove(&scene, 1);

	/* It darkens to black alone, not to another ground */
	CHECK_EQ(band.dimmed, 0);

	/* As many as there is room for, and one more: plane by plane then */
	l.count = GUI_SCENE_TILES;
	for (unsigned i = 0; i < l.count + 1; i++) {
		int x = i % 12 * 5, y = i / 12 * 6;

		l.tiles[i] =
			(struct gui_tile){ src,
					   { .bounds = { x, y, x + 3, y + 4 }, .opacity = 255 } };
	}
	for (int more = 0; more < 2; more++, l.count++) {
		band.opened = l.painted = 0;
		draw_composed(canvas, plain, &scene, &whole, false);
		draw_composed(canvas, once, &scene, &whole, true);
		CHECK_EQ(band.opened, !more);
		CHECK_EQ(l.painted, 1 + more);
		CHECK(!memcmp(plain, once, sizeof(plain)));
	}

	/* What is no picture, or a turned one, is painted in its place among the others */
	l.count = 2;
	l.other = true;
	band.opened = l.painted = 0;
	draw_composed(canvas, once, &scene, &whole, true);
	CHECK_EQ(band.opened, 0);
	CHECK_EQ(l.painted, 1);
	l.other = false;
	l.tiles[1].to.angle = 450;
	draw_composed(canvas, once, &scene, &whole, true);
	CHECK_EQ(band.opened, 0);
	CHECK_EQ(l.painted, 2);
	l.tiles[1].to.angle = 0;

	/* A plain ground, and a picture as it is, are left to LVGL's draw units */
	l.count = 0;
	draw_composed(canvas, once, &scene, &whole, true);
	l.count = 1;
	l.tiles[0].to = (struct gui_transform){ .bounds = { 3, 4, 25, 22 }, .opacity = 255 };
	draw_composed(canvas, once, &scene, &whole, true);
	CHECK_EQ(band.opened, 0);
	l.tiles[0].to.bounds.x2++;
	draw_composed(canvas, once, &scene, &whole, true);
	CHECK_EQ(band.opened, 1);

	/* Another content of the plane is not what was listed */
	l.listings = 0;
	CHECK(gui_scene_thaw(&scene, 0, paint_listed, &l));
	draw_composed(canvas, once, &scene, &whole, true);
	CHECK(gui_scene_live(&scene, 0, paint_listed, &l));
	draw_composed(canvas, once, &scene, &whole, true);
	CHECK_EQ(l.listings, 0);
	CHECK_EQ(band.opened, 1);

	gui_scene_bands(NULL);
	gui_scene_clear(&scene);
	gui_surface_put(id);
	lv_obj_delete(canvas);
	lv_obj_delete(obj);
	lv_draw_buf_destroy(src);
}

/* A picture that gets dark under another one, as the screen below a sheet does: every pixel has so
 * many 32nds of its light, at its own size or not, whoever darkens it, in bands of any height and
 * when a copy fails. The device darkens each band the picture is alone in, and no other */
static void check_dimmed(void)
{
	static const struct gui_bands with[] = {
		{ .open = band_open, .copy = band_copy, .wait = band_wait },
		{ .open = band_open, .copy = band_copy, .wait = band_wait, .dim = band_dim }
	};
	static uint16_t plain[COMPOSED_W * COMPOSED_H], once[COMPOSED_W * COMPOSED_H];
	static struct listed l;
	struct gui_scene scene = { 0 };
	struct gui_transform all = { .bounds = { 0, 0, COMPOSED_W - 1, COMPOSED_H - 1 },
				     .opacity = LV_OPA_COVER };
	lv_obj_t *canvas = lv_canvas_create(lv_screen_active());
	lv_draw_buf_t *bright[2], *dark[2];
	uint32_t seed = 5;
	unsigned seen = 0;

	for (int i = 0; i < 2; i++) {
		int w = i ? 23 : COMPOSED_W, h = i ? 19 : COMPOSED_H;

		bright[i] = lv_draw_buf_create(w, h, LV_COLOR_FORMAT_RGB565, 0);
		dark[i] = lv_draw_buf_create(w, h, LV_COLOR_FORMAT_RGB565, 0);
		CHECK(bright[i] != NULL && dark[i] != NULL);
		if (!bright[i] || !dark[i])
			return;
		for (int y = 0; y < h; y++)
			for (int x = 0; x < w; x++)
				*(uint16_t *)lv_draw_buf_goto_xy(bright[i], x, y) =
					(uint16_t)((y * w + x + i) * 7919);
	}
	CHECK(gui_scene_live(&scene, 0, paint_listed, &l));
	CHECK(gui_scene_tiles(&scene, 0, list_listed));
	CHECK(gui_scene_move(&scene, 0, &all));
	for (unsigned round = 0; round < 400; round++) {
		bool device = round & 1, small = roll(&seed, 2);
		/* All of them, and those next to none and to all */
		unsigned opacity = round < 256 ? round : roll(&seed, 256);
		unsigned light = (opacity + 4) / 8, rows, alone = 0;
		int top = (int)roll(&seed, COMPOSED_H + 20);
		lv_area_t clip = all.bounds;

		for (int y = 0; y < (int)dark[small]->header.h; y++)
			for (int x = 0; x < (int)dark[small]->header.w; x++)
				*(uint16_t *)lv_draw_buf_goto_xy(dark[small], x, y) =
					darker(pixel(bright[small], x, y), light);
		if (roll(&seed, 2)) {
			clip.x1 = roll(&seed, COMPOSED_W);
			clip.y1 = roll(&seed, COMPOSED_H);
			clip.x2 = clip.x1 + roll(&seed, COMPOSED_W - clip.x1);
			clip.y2 = clip.y1 + roll(&seed, COMPOSED_H - clip.y1);
		}
		l.count = 2;
		l.tiles[1] = (struct gui_tile){ bright[0], all };
		lv_area_move(&l.tiles[1].to.bounds, 0, top);
		l.tiles[1].to.radius = roll(&seed, 24);
		gui_scene_bands(NULL);
		l.tiles[0] = (struct gui_tile){ dark[small], all };
		draw_on(lv_color_black(), canvas, plain, &scene, &clip, false);

		gui_scene_bands(&with[device]);
		band.size = roll(&seed, 8) ? 4 * (1 + roll(&seed, 512)) : 0;
		band.opened = band.copies = band.dimmed = 0;
		band.refuse = roll(&seed, 4) ? 0 : 1 + roll(&seed, 6);
		band.fail = roll(&seed, 4) ? 0 : 1 + roll(&seed, 6);
		l.tiles[0] = (struct gui_tile){ bright[small], all };
		l.tiles[0].to.opacity = opacity;
		draw_on(lv_color_black(), canvas, once, &scene, &clip, true);
		CHECK(!band.pending);
		CHECK_EQ(band.opened, 1);
		CHECK_EQ(memcmp(plain, once, sizeof(plain)) ? (int)round : -1, -1);
		rows = band.size / 2 / LV_ALIGN_UP(lv_area_get_width(&clip) * 2, 4);
		for (int y = clip.y1; rows && y <= clip.y2; y += rows)
			alone += LV_MIN(clip.y2, y + (int)rows - 1) < top;
		CHECK_EQ(band.dimmed, device && light && light < 32 ? alone : 0);
		seen += band.dimmed;
	}
	CHECK(seen > 100);
	band.size = sizeof(band.memory);
	band.refuse = band.fail = 0;
	gui_scene_clear(&scene);
	gui_scene_bands(NULL);
	lv_obj_delete(canvas);
	for (int i = 0; i < 2; i++) {
		lv_draw_buf_destroy(bright[i]);
		lv_draw_buf_destroy(dark[i]);
	}
}

/* A picture at its own size is copied row by row: every pixel, and none beside it, wherever the row
 * starts in the picture and in what it is drawn to, and however short it is */
static void check_copied(void)
{
	static const struct gui_bands with = { band_open, band_copy, band_wait, NULL };
	static uint16_t out[COMPOSED_W * COMPOSED_H];
	static struct listed l;
	struct gui_scene scene = { 0 };
	struct gui_transform all = { .bounds = { 0, 0, COMPOSED_W - 1, COMPOSED_H - 1 },
				     .opacity = LV_OPA_COVER };
	lv_draw_buf_t *src = lv_draw_buf_create(23, 5, LV_COLOR_FORMAT_RGB565, 0);
	lv_obj_t *canvas = lv_canvas_create(lv_screen_active());
	const uint16_t ground = lv_color_to_u16(lv_color_hex(0x204060));
	int wrong = 0;

	CHECK(src != NULL);
	if (!src)
		return;
	for (int y = 0; y < 5; y++)
		for (int x = 0; x < 23; x++)
			((uint16_t *)(src->data + y * src->header.stride))[x] =
				(uint16_t)((y * 23 + x + 1) * 7919);
	CHECK(gui_scene_live(&scene, 0, paint_listed, &l));
	CHECK(gui_scene_tiles(&scene, 0, list_listed));
	CHECK(gui_scene_move(&scene, 0, &all));
	gui_scene_bands(&with);
	band.refuse = band.fail = 0;
	/* Two side by side, as pages that slide */
	l.count = 2;
	for (int x = -9; x < 9; x++) {
		for (int n = 0; n < 2; n++)
			l.tiles[n] = (struct gui_tile){
				src,
				{ .bounds = { x + n * 23, 1, x + n * 23 + 22, 5 }, .opacity = 255 }
			};
		for (int x1 = 0; x1 < 5; x1++)
			for (int x2 = x1; x2 < COMPOSED_W; x2++) {
				lv_area_t clip = { x1, 0, x2, 6 };

				band.size = x2 & 1 ? sizeof(band.memory) : 0;
				draw_composed(canvas, out, &scene, &clip, true);
				for (int py = 0; py < 8; py++)
					for (int px = 0; px < COMPOSED_W; px++) {
						int at = px - x;
						uint16_t want = ground;

						if (px < x1 || px > x2 || py > 6)
							want = 0x1234;
						else if (at >= 0 && at < 46 && py >= 1 && py < 6)
							want = pixel(src, at % 23, py - 1);
						wrong += out[py * COMPOSED_W + px] != want;
					}
			}
	}
	CHECK_EQ(wrong, 0);
	band.size = sizeof(band.memory);
	gui_scene_clear(&scene);
	gui_scene_bands(NULL);
	lv_obj_delete(canvas);
	lv_draw_buf_destroy(src);
}

static void sample_motion(void *owner, int32_t value, bool final)
{
	int *events = owner;
	events[0] = value;
	if (final)
		events[1]++;
}

/* Past the first steps of a slide let go of, one a refresh of the display, and before its end */
#define A_WHILE (CONFIG_JANUS_TR_SLIDE_MS / 5)

/* Where the image that shows the picture is on the screen, or far away if none does */
#define NOWHERE 100000
static int32_t x_of(const lv_draw_buf_t *pic)
{
	lv_obj_update_layout(lv_screen_active());
	for (uint32_t i = 0; image(i) != NULL; i++) {
		const lv_draw_buf_t *src = lv_image_get_src(image(i));

		if (memcmp(lv_draw_buf_goto_xy(src, 0, 0), lv_draw_buf_goto_xy(pic, 0, 0), 8) == 0)
			return lv_obj_get_x(image(i));
	}
	return NOWHERE;
}

/* The pixel of a page's picture at a point of the page, by the picture it was at the start */
static uint16_t shown_at(const lv_draw_buf_t *pic, const lv_area_t *at)
{
	for (uint32_t i = 0; image(i) != NULL; i++) {
		const lv_draw_buf_t *src = lv_image_get_src(image(i));

		if (memcmp(lv_draw_buf_goto_xy(src, 0, 0), lv_draw_buf_goto_xy(pic, 0, 0), 8) == 0)
			return *(const uint16_t *)lv_draw_buf_goto_xy(src, at->x1, at->y1);
	}
	return 0;
}

/* A widget pressed under the pictures shows it in the page's own, and that it was let go of */
static void check_touch(lv_obj_t *key, const lv_draw_buf_t *pic)
{
	uint16_t plain, pressed = lv_color_to_u16(lv_color_hex(0xffffff));
	lv_area_t at;

	lv_obj_get_coords(key, &at);
	plain = *(const uint16_t *)lv_draw_buf_goto_xy(pic, at.x1, at.y1);
	CHECK(plain != pressed);
	/* Told before the widget changes, as the pointer tells it */
	gui_still_changed(key);
	lv_obj_add_state(key, LV_STATE_PRESSED);
	CHECK_EQ(shown_at(pic, &at), plain);
	run_for(CONFIG_LV_DEF_REFR_PERIOD);
	CHECK(tr_busy());
	CHECK_EQ(shown_at(pic, &at), pressed);
	gui_still_changed(key);
	lv_obj_remove_state(key, LV_STATE_PRESSED);
	run_for(CONFIG_LV_DEF_REFR_PERIOD);
	CHECK(tr_busy());
	CHECK_EQ(shown_at(pic, &at), plain);
}

/*
 * A press during a slide: it is over for its caller, the page it leads to is shown, and takes the
 * press, and nothing on the screen moves for it. The pictures go on from there to their places,
 * and the next slide takes them along: the pages stay side by side
 */
static void check_settle(void)
{
	int32_t w = lv_obj_get_width(lv_screen_active());
	lv_obj_t *a = box(lv_color_hex(0x102030));
	lv_obj_t *b = box(lv_color_hex(0x405060));
	lv_obj_t *c = box(lv_color_hex(0x708090));
	lv_obj_t *page[] = { a, b, c };
	lv_obj_t *key = lv_obj_create(b);
	lv_draw_buf_t *pic[3];
	lv_mem_monitor_t before, after;
	struct tr_run *r;
	int n = s_done.n;
	int32_t x, last;
	size_t bytes;

	lv_obj_remove_style_all(key);
	lv_obj_set_size(key, 20, 20);
	lv_obj_center(key);
	lv_obj_set_style_bg_color(key, lv_color_hex(0xffffff), LV_STATE_PRESSED);
	lv_obj_set_style_bg_opa(key, LV_OPA_COVER, LV_STATE_PRESSED);
	for (int i = 0; i < 3; i++) {
		lv_obj_set_hidden(page[i], false);
		pic[i] = lv_snapshot_take(page[i], LV_COLOR_FORMAT_RGB565);
		lv_obj_set_hidden(page[i], i > 0);
		CHECK(pic[i] != NULL);
		if (!pic[i])
			return;
	}
	/* The images reach out of this screen, which scrolls; a page's stage does not */
	lv_obj_set_scrollbar_mode(lv_screen_active(), LV_SCROLLBAR_MODE_OFF);
	gui_step();
	bytes = gui_surface_bytes();
	lv_mem_monitor(&before);

	/* Let go at a quarter and pressed soon after */
	r = tr_start(b, a, TR_FROM_RIGHT, TR_DRAG, on_done, &s_done);
	tr_drag(r, TR_ONE / 4);
	tr_release(r, true);
	run_for(A_WHILE);
	x = x_of(pic[1]);
	CHECK(x > 0 && x < w * 3 / 4);
	tr_settle(r);
	CHECK_EQ(s_done.n, n + 1);
	CHECK(s_done.completed && s_done.user == &s_done);
	CHECK(!hidden(b) && hidden(a));
	CHECK(tr_for(a) == NULL && tr_for(b) == NULL && tr_serial(r) == 0);
	CHECK(tr_busy());
	CHECK_EQ(x_of(pic[1]), x);
	check_slid(pic[0], x - w, pic[1], x);
	check_touch(key, pic[1]);
	x = x_of(pic[1]);
	check_slid(pic[0], x - w, pic[1], x);
	/* On to its place, never back; then the page itself, and no callback again */
	for (int i = 0; i < 100 && tr_busy(); i++) {
		last = x;
		run_for(5);
		x = tr_busy() ? x_of(pic[1]) : 0;
		CHECK(x >= 0 && x <= last);
	}
	CHECK(!tr_busy());
	CHECK_EQ(images(), 0);
	CHECK_EQ(gui_surface_bytes(), bytes);
	CHECK_EQ(s_done.n, n + 1);
	lv_mem_monitor(&after);
	check_released(before, after);

	/* One that goes back settles where it goes back to */
	r = tr_start(a, b, TR_FROM_LEFT, TR_DRAG, on_done, NULL);
	tr_drag(r, TR_ONE / 2);
	tr_release(r, false);
	run_for(A_WHILE);
	x = x_of(pic[1]);
	tr_settle(r);
	CHECK(s_done.n == n + 2 && !s_done.completed);
	CHECK(!hidden(b) && hidden(a));
	CHECK_EQ(x_of(pic[1]), x);

	/* On to a third page from there: the three side by side from the first, to the pixel */
	r = tr_start(c, b, TR_FROM_RIGHT, TR_DRAG, on_done, NULL);
	CHECK(r != NULL && tr_for(b) == r);
	CHECK_EQ(images(), 3);
	CHECK_EQ(x_of(pic[1]), x);
	CHECK_EQ(x_of(pic[0]), x - w);
	CHECK_EQ(x_of(pic[2]), x + w);
	check_slid(pic[0], x - w, pic[1], x);
	tr_drag(r, TR_ONE / 4);
	CHECK_EQ(x_of(pic[1]), x - w / 4);
	/* What was left goes while the finger holds still, and the first page with it */
	run_for(CONFIG_JANUS_TR_SLIDE_MS);
	CHECK(tr_busy() && s_done.n == n + 2);
	CHECK_EQ(images(), 2);
	CHECK_EQ(x_of(pic[1]), -w / 4);
	check_slid(pic[1], -w / 4, pic[2], w - w / 4);
	tr_release(r, true);
	run_for(A_WHILE);
	x = x_of(pic[2]);
	tr_settle(r);
	CHECK(s_done.n == n + 3 && s_done.completed);

	/* And back at once: the picture of the page just left is taken again, not made again */
	bytes = gui_surface_bytes();
	r = tr_start(b, c, TR_FROM_LEFT, TR_DRAG, on_done, NULL);
	CHECK_EQ(images(), 2);
	CHECK_EQ(gui_surface_bytes(), bytes);
	CHECK_EQ(x_of(pic[2]), x);
	CHECK_EQ(x_of(pic[1]), x - w);
	/* A finger that goes on that way takes the page in no further than its place */
	tr_drag(r, TR_ONE);
	CHECK_EQ(x_of(pic[1]), 0);
	tr_release(r, true);
	run_for(CONFIG_JANUS_TR_SLIDE_MS);
	CHECK(!tr_busy() && s_done.n == n + 4 && s_done.completed);
	CHECK(!hidden(b) && hidden(a) && hidden(c));

	/* Ended at once while something is left of the one before: all of it is */
	r = tr_start(a, b, TR_FROM_LEFT, 0, on_done, NULL);
	run_for(CONFIG_JANUS_TR_SLIDE_MS / 3);
	tr_settle(r);
	r = tr_start(b, a, TR_FROM_RIGHT, TR_DRAG, on_done, NULL);
	tr_finish(r);
	CHECK(!tr_busy() && s_done.n == n + 6 && !s_done.completed);
	CHECK(!hidden(a) && hidden(b));
	CHECK_EQ(images(), 0);

	/* The page hidden from under the pictures takes them away before the next frame */
	r = tr_start(b, a, TR_FROM_RIGHT, 0, on_done, NULL);
	run_for(CONFIG_JANUS_TR_SLIDE_MS / 3);
	tr_settle(r);
	CHECK(tr_busy());
	lv_obj_set_hidden(b, true);
	lv_obj_set_hidden(a, false);
	run_for(10);
	CHECK(!tr_busy());
	CHECK_EQ(images(), 0);
	/* So does the page deleted, and the other one deleted leaves them */
	r = tr_start(c, a, TR_FROM_RIGHT, 0, on_done, NULL);
	run_for(CONFIG_JANUS_TR_SLIDE_MS / 3);
	tr_settle(r);
	lv_obj_delete(a);
	run_for(10);
	CHECK(tr_busy());
	CHECK_EQ(images(), 2);
	lv_obj_delete(c);
	run_for(10);
	CHECK(!tr_busy());
	CHECK_EQ(images(), 0);

	/* Without pictures, as with one that follows the finger, it ends as tr_finish() ends it */
	a = box(lv_color_hex(0x102030));
	r = tr_start(b, a, TR_FROM_RIGHT, TR_DRAG, on_done, NULL);
	n = s_done.n;
	tr_drag(r, TR_ONE / 2);
	tr_settle(r);
	CHECK(!tr_busy() && s_done.n == n + 1 && !s_done.completed);
	tr_settle(NULL);
	tr_settle(r);
	CHECK_EQ(s_done.n, n + 1);
	lv_obj_delete(a);
	lv_obj_delete(b);
	lv_obj_set_scrollbar_mode(lv_screen_active(), LV_SCROLLBAR_MODE_AUTO);
	for (int i = 0; i < 3; i++)
		lv_draw_buf_destroy(pic[i]);
}

/*
 * Swipes that come faster than the pages can move: the screen is all pages at any time, side by
 * side, and they never go back, though the strip gets behind by more than the pictures there are
 */
static void check_behind(void)
{
	int32_t w = lv_obj_get_width(lv_screen_active()), x;
	lv_obj_t *page[] = { box(lv_color_hex(0x102030)), box(lv_color_hex(0x405060)),
			     box(lv_color_hex(0x708090)) };
	lv_draw_buf_t *pic[3];
	gui_surface_t hog[12];
	size_t held = 0, bytes;
	struct tr_run *r;

	for (int i = 0; i < 3; i++) {
		lv_obj_set_hidden(page[i], false);
		pic[i] = lv_snapshot_take(page[i], LV_COLOR_FORMAT_RGB565);
		lv_obj_set_hidden(page[i], i > 0);
		CHECK(pic[i] != NULL);
		if (!pic[i])
			return;
	}
	lv_obj_set_scrollbar_mode(lv_screen_active(), LV_SCROLLBAR_MODE_OFF);
	gui_step();
	bytes = gui_surface_bytes();
	/* Round and round to the left, each pressed again soon after it was let go of */
	for (int i = 0; i < 6; i++) {
		int out = i % 3, in = (i + 1) % 3, before = (i + 2) % 3;

		r = tr_start(page[in], page[out], TR_FROM_LEFT, TR_DRAG, NULL, NULL);
		x = x_of(pic[out]);
		CHECK(x <= 0 && x_of(pic[in]) == x - w);
		if (x < 0) {
			CHECK_EQ(x_of(pic[before]), x + w);
			check_slid(pic[out], x, pic[before], x + w);
		}
		tr_release(r, true);
		run_for(CONFIG_JANUS_TR_SLIDE_MS / 12);
		tr_settle(r);
		x = x_of(pic[in]);
		CHECK(x < 0 && x >= -w && x_of(pic[out]) == x + w);
		check_slid(pic[in], x, pic[out], x + w);
	}
	/* No room for the picture of the page left before: no gap, but a page in its place */
	while (held < sizeof(hog) / sizeof(hog[0]) &&
	       (hog[held] = gui_capture(page[0], LV_COLOR_FORMAT_RGB565)) != 0)
		held++;
	CHECK(held > 0 && held < sizeof(hog) / sizeof(hog[0]));
	r = tr_start(page[1], page[0], TR_FROM_LEFT, TR_DRAG, NULL, NULL);
	CHECK_EQ(images(), 2);
	CHECK_EQ(x_of(pic[0]), 0);
	CHECK_EQ(x_of(pic[1]), -w);
	tr_finish(r);
	while (held > 0)
		gui_surface_put(hog[--held]);
	CHECK(!tr_busy() && !hidden(page[0]) && hidden(page[1]) && hidden(page[2]));
	CHECK_EQ(images(), 0);
	CHECK_EQ(gui_surface_bytes(), bytes);
	lv_obj_set_scrollbar_mode(lv_screen_active(), LV_SCROLLBAR_MODE_AUTO);
	for (int i = 0; i < 3; i++) {
		lv_obj_delete(page[i]);
		lv_draw_buf_destroy(pic[i]);
	}
}

static void check_motion(void)
{
	struct gui_motion a = { 0 }, b = { 0 };
	int left[2] = { 0 }, right[2] = { 0 };
	int32_t previous;
	gui_motion_to(&a, 1024, 240, sample_motion, left);
	gui_motion_to(&b, 4096, 320, sample_motion, right);
	run_for(75);
	CHECK(left[0] > 0 && left[0] < 1024 && right[0] > 0);
	previous = left[0];
	gui_motion_to(&a, 0, 100, sample_motion, left);
	CHECK_EQ(left[0], previous);
	CHECK(a.velocity > 0);
	run_for(125);
	CHECK(!a.active && b.active);
	CHECK_EQ(left[0], 0);
	CHECK_EQ(left[1], 1);
	gui_motion_finish(&b);
	gui_motion_finish(&b);
	CHECK_EQ(right[0], 4096);
	CHECK_EQ(right[1], 1);
	gui_motion_to(&b, 0, 100, sample_motion, right);
	gui_motion_stop(&b);
	run_for(140);
	CHECK_EQ(right[1], 1);
}

void test_transition(void)
{
	lv_obj_t *a = box(lv_color_hex(0x102030));
	lv_obj_t *b = box(lv_color_hex(0x405060));
	int32_t w = lv_obj_get_width(lv_screen_active());
	lv_mem_monitor_t before, after;
	gui_surface_t hog[12];
	size_t held;
	struct tr_run *r;
	uint32_t t0;

	lv_obj_set_hidden(b, true);
	lv_obj_update_layout(a);
	CHECK(tr_start(NULL, a, TR_FROM_RIGHT, 0, on_done, NULL) == NULL);
	CHECK(tr_start(a, a, TR_FROM_RIGHT, 0, on_done, NULL) == NULL);
	CHECK(!tr_busy());
	/*
	 * Count from after a first slide, which lays LVGL's memory out anew without keeping any
	 * of it: the screen's array of its children grows for the two images and moves, and stays
	 * where it went when it shrinks back, so a hole is left where it was. From then on, each
	 * slide leaves the memory as it found it.
	 */
	tr_start(b, a, TR_FROM_RIGHT, 0, NULL, NULL);
	tr_finish(tr_for(a));
	tr_start(a, b, TR_FROM_LEFT, 0, NULL, NULL);
	tr_finish(tr_for(a));
	gui_step();
	lv_mem_monitor(&before);

	/* Where a picture does not fit, the pages move themselves, and have their offsets back */
	held = 0;
	while (held < sizeof(hog) / sizeof(hog[0]) &&
	       (hog[held] = gui_capture(a, LV_COLOR_FORMAT_RGB565)) != 0)
		held++;
	CHECK(held > 0);
	r = tr_start(b, a, TR_FROM_RIGHT, TR_DRAG, NULL, NULL);
	while (held > 0)
		gui_surface_put(hog[--held]);
	CHECK(r && !hidden(a) && !hidden(b));
	tr_drag(r, TR_ONE / 2);
	CHECK_EQ(lv_obj_get_style_translate_x(a, 0), -w / 2);
	CHECK_EQ(lv_obj_get_style_translate_x(b, 0), w / 2);
	CHECK_EQ(images(), 0);
	tr_finish(r);
	CHECK_EQ(lv_obj_get_style_translate_x(a, 0), 0);
	CHECK_EQ(lv_obj_get_style_translate_x(b, 0), 0);
	CHECK(!hidden(a) && hidden(b));
	gui_step();
	lv_mem_monitor(&before);

	/* Every step of the images on the screen, by the odd pixel too */
	{
		lv_draw_buf_t *pic[2];

		lv_obj_set_hidden(b, false);
		pic[0] = lv_snapshot_take(a, LV_COLOR_FORMAT_RGB565);
		pic[1] = lv_snapshot_take(b, LV_COLOR_FORMAT_RGB565);
		lv_obj_set_hidden(b, true);
		CHECK(pic[0] && pic[1]);
		/* The images reach out of this screen, which scrolls; a page's stage does not */
		lv_obj_set_scrollbar_mode(lv_screen_active(), LV_SCROLLBAR_MODE_OFF);
		r = tr_start(b, a, TR_FROM_RIGHT, TR_DRAG, NULL, NULL);
		for (int32_t p = 0; pic[0] && pic[1] && p <= TR_ONE; p += TR_ONE / 16 + 3) {
			tr_drag(r, p);
			check_slid(pic[0], out_x(), pic[1], in_x());
		}
		tr_finish(r);
		lv_obj_set_scrollbar_mode(lv_screen_active(), LV_SCROLLBAR_MODE_AUTO);
		CHECK(!hidden(a) && hidden(b));
		for (int i = 0; i < 2; i++) {
			if (pic[i])
				lv_draw_buf_destroy(pic[i]);
		}
	}
	gui_step();
	lv_mem_monitor(&before);

	/* Following a finger: both boxes hidden, the images where the progress puts them */
	r = tr_start(b, a, TR_FROM_RIGHT, TR_DRAG, on_done, &s_done);
	CHECK(r != NULL && tr_busy());
	CHECK(hidden(a) && hidden(b));
	CHECK_EQ(images(), 2);
	CHECK_EQ(in_x(), w);
	CHECK_EQ(out_x(), 0);
	tr_drag(r, TR_ONE / 2);
	CHECK_EQ(in_x(), w / 2);
	CHECK_EQ(out_x(), -w / 2);
	tr_drag(r, TR_ONE / 4);
	CHECK_EQ(in_x(), w * 3 / 4);
	CHECK_EQ(out_x(), -w / 4);
	tr_drag(r, -100);
	CHECK_EQ(in_x(), w);
	tr_drag(r, TR_ONE / 2);

	/* Let go past half: it slides the rest, half the time, and b is left */
	t0 = osal_time_ms();
	tr_release(r, true);
	tr_drag(r, 0);
	CHECK_EQ(in_x(), w / 2);
	while (tr_busy() && osal_time_ms() - t0 < 2 * CONFIG_JANUS_TR_SLIDE_MS)
		run_for(5);
	CHECK(!tr_busy());
	CHECK(osal_time_ms() - t0 >= CONFIG_JANUS_TR_SLIDE_MS / 2);
	CHECK(osal_time_ms() - t0 <= CONFIG_JANUS_TR_SLIDE_MS / 2 + 40);
	CHECK_EQ(s_done.n, 1);
	CHECK(s_done.completed);
	CHECK(s_done.user == &s_done);
	CHECK(!hidden(b) && hidden(a));
	CHECK_EQ(images(), 0);
	gui_step();
	lv_mem_monitor(&after);
	CHECK_EQ(after.total_size - after.free_size, before.total_size - before.free_size);

	/* Back from the left, let go: it slides back, and b stays */
	r = tr_start(a, b, TR_FROM_LEFT, TR_DRAG, on_done, NULL);
	CHECK(r != NULL);
	CHECK_EQ(in_x(), -w);
	tr_drag(r, TR_ONE / 2);
	CHECK_EQ(in_x(), -w / 2);
	CHECK_EQ(out_x(), w / 2);
	tr_release(r, false);
	run_for(CONFIG_JANUS_TR_SLIDE_MS);
	CHECK_EQ(s_done.n, 2);
	CHECK(!s_done.completed);
	CHECK(!hidden(b) && hidden(a));

	/* By itself, in the whole time; tr_finish(tr_for(a)) ends it there at once */
	r = tr_start(a, b, TR_FROM_RIGHT, 0, on_done, NULL);
	CHECK(r != NULL);
	run_for(CONFIG_JANUS_TR_SLIDE_MS / 2);
	CHECK(tr_busy());
	CHECK_EQ(s_done.n, 2);
	tr_finish(tr_for(a));
	CHECK(!tr_busy());
	CHECK_EQ(s_done.n, 3);
	CHECK(s_done.completed);
	CHECK(!hidden(a) && hidden(b));
	CHECK_EQ(images(), 0);

	/* A drag never let go did not happen */
	r = tr_start(b, a, TR_FROM_RIGHT, TR_DRAG, on_done, NULL);
	tr_drag(r, TR_ONE * 3 / 4);
	tr_finish(tr_for(a));
	CHECK_EQ(s_done.n, 4);
	CHECK(!s_done.completed);
	CHECK(!hidden(a) && hidden(b));

	/* A new one ends the one running first */
	r = tr_start(b, a, TR_FROM_RIGHT, 0, on_done, NULL);
	CHECK(tr_start(a, b, TR_FROM_LEFT, TR_DRAG, on_done, NULL) != NULL);
	CHECK_EQ(s_done.n, 5);
	CHECK(s_done.completed);
	CHECK_EQ(images(), 2);
	tr_finish(tr_for(a));
	CHECK_EQ(s_done.n, 6);
	CHECK(!s_done.completed);
	CHECK(!hidden(b) && hidden(a));

	gui_step();
	lv_mem_monitor(&after);
	CHECK_EQ(after.total_size - after.free_size, before.total_size - before.free_size);

	check_fade(b, a);
	check_zoom(b, a);
	check_fading();
	check_picture_order();
	check_clipped();
	check_spare();
	check_canvas_release();
	check_scene(b);
	check_backdrop();
	check_composed();
	check_dimmed();
	check_copied();
	check_motion();
	lv_obj_delete(a);
	lv_obj_delete(b);
	check_settle();
	check_behind();
}
