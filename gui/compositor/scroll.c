// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * A list that scrolls, on a picture of its content (gui/scroll.h). One list at a time has one.
 *
 * The picture is as large as the list and holds the rows in sight. Row y of the content is row y
 * modulo the height of the picture: a row stays where it is for as long as it is in sight, and one
 * that comes into sight takes the place of the one that left. So a frame draws the new rows only,
 * and the picture is shown in two parts, one above the other.
 *
 * What shows it is the view, a child of the list that does not scroll with it and covers it, so
 * that LVGL draws nothing behind it. The list draws its scroll bar over it as over any child. Where
 * the picture is not up to date the view covers and draws nothing, and LVGL draws the list as it
 * does without one.
 *
 * What of the content changes is what LVGL is told to draw again: its area is noted, and drawn
 * into the picture as the next frame starts. The one area that says nothing is that of the whole
 * list, which each scroll step has LVGL draw again.
 */
#include "gui/scroll.h"
#include "compositor/still.h"
#include "compositor/surface.h"
#include "core/core.h"
#include "gui/gui.h"

/* The picture goes this long after the last step, unless a finger is still there */
#define REST_MS 120
/* The rows drawn in one step ahead of a scroll: 4 ms at most on the watch */
#define AHEAD 96
/* Changes noted for a frame; one more is joined to the last */
#define CHANGES 8
/* A list of which at least half changes in so many frames in a row is not worth a picture */
#define BUSY_FRAMES 3

static struct {
	lv_obj_t *list;
	/* 0 when another surface has needed its room; LVGL then draws the list as before */
	gui_surface_t picture;
	/* There while it scrolls */
	lv_obj_t *view;
	lv_timer_t *rest;
	int32_t w, h;
	/* How far the content is scrolled across, as the picture has it */
	int32_t across;
	lv_color_t ground;
	/* The rows of the content that the picture has, to not included */
	int32_t from, to;
	/* What has changed of them: rows of the content, columns from the list's left edge */
	lv_area_t changes[CHANGES];
	unsigned count;
	/* Scrolled since the timer ran, and since LVGL was last told to draw the whole list */
	bool scrolled, told;
	/* What LVGL is told is the view's own coming or going */
	bool own;
	/* How many pixels have changed since the last frame, how many frames in a row it were many,
	 * and that the list has no picture until it rests */
	uint32_t pixels;
	unsigned busy;
	bool refused;
} s;
/* LVGL draws a frame. The areas it then tells the display are not to be drawn: it asks how the
 * panel has them rounded */
static bool drawing;
/* The list whose picture stays until then, on LVGL's clock (gui_scroll_keep()). It may be gone: it
 * is only compared */
static struct {
	const lv_obj_t *list;
	uint32_t until;
} kept;

static int32_t floor_div(int32_t a, int32_t b)
{
	return a / b - (a % b < 0);
}

static bool inside(const lv_area_t *a, const lv_area_t *of, int32_t margin)
{
	return a->x1 >= of->x1 + margin && a->y1 >= of->y1 + margin && a->x2 <= of->x2 - margin &&
	       a->y2 <= of->y2 - margin;
}

static bool meet(const lv_area_t *a, const lv_area_t *b)
{
	return a->x1 <= b->x2 && b->x1 <= a->x2 && a->y1 <= b->y2 && b->y1 <= a->y2;
}

/* Whether nothing but its children and a plain ground shows of an object */
static bool bare(lv_obj_t *obj)
{
	return surface_plain(obj) && !lv_obj_get_style_border_width(obj, 0) &&
	       !lv_obj_get_style_bg_image_src(obj, 0) &&
	       lv_obj_get_style_bg_grad_dir(obj, 0) == LV_GRAD_DIR_NONE;
}

/* The one color behind the content of a list, if that is all there is behind it */
static bool find_ground(lv_obj_t *list, lv_color_t *ground)
{
	lv_display_t *display = lv_obj_get_display(list);
	const lv_area_t panel = { 0, 0, lv_display_get_horizontal_resolution(display) - 1,
				  lv_display_get_vertical_resolution(display) - 1 };
	lv_obj_t *obj = list, *parent;
	lv_area_t at, area;

	lv_obj_get_coords(list, &at);
	if (!inside(&at, &panel, 0) || lv_obj_get_style_opa_recursive(list, 0) < LV_OPA_MAX)
		return false;
	for (uint32_t i = 0; i < lv_obj_get_child_count(list); i++) {
		obj = lv_obj_get_child(list, (int32_t)i);
		if (obj != s.view && lv_obj_is_floating(obj) && !lv_obj_is_hidden(obj))
			return false;
	}
	for (obj = list; obj && bare(obj); obj = parent) {
		lv_opa_t opa = lv_obj_get_style_bg_opa(obj, 0);

		lv_obj_get_coords(obj, &area);
		if (!inside(&at, &area, 0))
			return false;
		if (opa >= LV_OPA_MAX) {
			*ground = lv_obj_get_style_bg_color_filtered(obj, 0);
			return !lv_obj_get_style_radius(obj, 0) ||
			       inside(&at, &area, lv_obj_get_style_radius(obj, 0));
		}
		if (opa > LV_OPA_MIN)
			return false;
		parent = lv_obj_get_parent(obj);
		for (int32_t i = lv_obj_get_index(obj) - 1; parent && i >= 0; i--) {
			lv_obj_t *behind = lv_obj_get_child(parent, i);

			lv_obj_get_coords(behind, &area);
			if (!lv_obj_is_hidden(behind) && meet(&at, &area))
				return false;
		}
	}
	return false;
}

/* Where the picture lies on the display with the rows from turn * its height on */
static lv_area_t place(int32_t turn)
{
	lv_area_t at;

	lv_obj_get_coords(s.list, &at);
	at.y1 += turn * s.h - lv_obj_get_scroll_y(s.list);
	at.y2 = at.y1 + s.h - 1;
	return at;
}

/* Draw the rows of the content from up to to, within the columns, into the picture */
static void draw(int32_t from, int32_t to, int32_t x1, int32_t x2)
{
	const struct surface_list what = { s.list, s.view, s.ground };

	while (from < to) {
		int32_t turn = floor_div(from, s.h);
		int32_t end = LV_MIN(to, (turn + 1) * s.h);
		lv_area_t whole = place(turn), part = whole;

		part.x1 = whole.x1 + x1;
		part.x2 = whole.x1 + x2;
		part.y1 = whole.y1 + from - turn * s.h;
		part.y2 = part.y1 + end - from - 1;
		surface_paint(s.picture, &whole, &part, &what);
		from = end;
	}
}

/* Have the picture hold the rows in sight, at most of them drawn now */
static void follow(int32_t most)
{
	int32_t top = lv_obj_get_scroll_y(s.list), bottom = top + s.h, end;

	if (!s.picture)
		return;
	s.from = LV_MAX(s.from, top);
	s.to = LV_MIN(s.to, bottom);
	if (s.from >= s.to)
		s.from = s.to = top;
	end = LV_MIN(s.from, top + most);
	draw(top, end, 0, s.w - 1);
	most -= end - top;
	if (end < s.from)
		return;
	s.from = top;
	end = LV_MIN(bottom, s.to + most);
	draw(s.to, end, 0, s.w - 1);
	s.to = end;
}

/* Forget the picture's rows, all of which are to be drawn again */
static void forget(void)
{
	s.from = s.to = 0;
	s.count = 0;
}

static void end(void)
{
	lv_obj_t *view = s.view;
	lv_timer_t *rest = s.rest;

	gui_cancel(&s);
	gui_surface_put(s.picture);
	s.view = NULL;
	s.own = true;
	if (view)
		lv_obj_delete(view);
	if (rest)
		lv_timer_delete(rest);
	lv_memzero(&s, sizeof(s));
}

/* The room is needed elsewhere. This may be while the view is drawn, so it stays */
bool scroll_give(void)
{
	gui_surface_t picture = s.picture;

	s.picture = 0;
	forget();
	gui_surface_put(picture);
	return picture != 0;
}

/* Draw the list as before until it rests */
static void refuse(void)
{
	(void)scroll_give();
	s.refused = true;
}

/* What has changed may be the ground: whether there still is a plain one, for a picture on it */
static bool same_ground(void)
{
	lv_color_t ground;

	if (!s.pixels)
		return true;
	if (!find_ground(s.list, &ground)) {
		refuse();
		return false;
	}
	if (!lv_color_eq(ground, s.ground))
		forget();
	s.ground = ground;
	return true;
}

void gui_scroll_keep(const lv_obj_t *list, uint32_t ms)
{
	kept.list = list;
	kept.until = lv_tick_get() + ms;
}

static void rest(lv_timer_t *timer)
{
	bool keep = s.list == kept.list && (int32_t)(kept.until - lv_tick_get()) > 0;

	(void)timer;
	if (s.scrolled || keep || gui_pressed() || lv_obj_is_scrolling(s.list)) {
		s.scrolled = false;
		return;
	}
	end();
	/* The page looks another now, and has its room again */
	still_unsettle();
}

/* A picture for the list, with nothing in it yet; that of another one goes. need: a surface's */
static bool begin(lv_obj_t *list, enum surface_need need)
{
	lv_color_t ground;

	if (s.list && s.list != list)
		end();
	if (s.picture)
		return true;
	if (s.refused || !find_ground(list, &ground))
		return false;
	s.w = lv_obj_get_width(list);
	s.h = lv_obj_get_height(list);
	s.picture = surface_blank(s.w, s.h, need);
	if (!s.picture)
		return false;
	s.list = list;
	s.ground = ground;
	s.across = lv_obj_get_scroll_x(list);
	forget();
	if (!s.rest)
		s.rest = lv_timer_create(rest, REST_MS, NULL);
	if (s.rest)
		return true;
	end();
	return false;
}

/* A step of the picture ahead of a scroll */
static void ahead(void *user)
{
	(void)user;
	if (!s.picture || s.view)
		return;
	follow(AHEAD);
	if (s.to - s.from < s.h)
		(void)gui_defer(ahead, &s);
}

/* Whether the picture has all of an area as it is now */
static bool has(const lv_area_t *area)
{
	int32_t top = lv_obj_get_scroll_y(s.list);
	lv_area_t at, rows;

	lv_obj_get_coords(s.list, &at);
	rows = (lv_area_t){ area->x1 - at.x1, area->y1 - at.y1 + top, area->x2 - at.x1,
			    area->y2 - at.y1 + top };
	if (!s.picture || rows.y1 < s.from || rows.y2 >= s.to)
		return false;
	for (unsigned i = 0; i < s.count; i++) {
		if (meet(&rows, &s.changes[i]))
			return false;
	}
	return true;
}

/* Where the picture is not up to date the view is as if it were not there */
static void check_cover(lv_event_t *e)
{
	if (has(lv_event_get_cover_area(e)))
		return;
	lv_event_set_cover_res(e, LV_COVER_RES_NOT_COVER);
	lv_event_stop_processing(e);
}

static void draw_view(lv_event_t *e)
{
	lv_layer_t *layer = lv_event_get_layer(e);
	struct gui_scene scene = { 0 };
	int32_t turn = floor_div(lv_obj_get_scroll_y(s.list), s.h);
	lv_area_t clip;

	lv_event_stop_processing(e);
	lv_obj_get_coords(s.view, &clip);
	if (!gui_paint_clip(layer, &clip) || !has(&clip))
		return;
	for (unsigned i = 0; i < 2; i++) {
		struct gui_transform at = { .bounds = place(turn + (int32_t)i),
					    .opacity = LV_OPA_COVER };

		if (!gui_scene_snapshot(&scene, i, s.picture) || !gui_scene_move(&scene, i, &at))
			LV_LOG_ERROR("scroll: the picture is gone");
	}
	gui_scene_compose(&scene, layer, s.ground);
	gui_scene_clear(&scene);
}

static bool show(void)
{
	lv_obj_t *v;

	if (s.view)
		return true;
	s.own = true;
	v = lv_obj_create(s.list);
	if (v) {
		lv_obj_remove_style_all(v);
		lv_obj_set_floating(v, true);
		lv_obj_set_clickable(v, false);
		lv_obj_set_snappable(v, false);
		/* So that LVGL draws nothing behind it */
		lv_obj_set_style_bg_opa(v, LV_OPA_COVER, 0);
		lv_obj_set_size(v, s.w, s.h);
		lv_obj_set_pos(v, -lv_obj_get_style_space_left(s.list, 0),
			       -lv_obj_get_style_space_top(s.list, 0));
		lv_obj_add_event_cb(v, check_cover, LV_EVENT_COVER_CHECK | LV_EVENT_PREPROCESS,
				    NULL);
		lv_obj_add_event_cb(v, draw_view, LV_EVENT_DRAW_MAIN | LV_EVENT_PREPROCESS, NULL);
		s.view = v;
		lv_obj_update_layout(v);
	}
	s.own = false;
	return v != NULL;
}

/* The list has moved, for LVGL to draw it all again */
static void scrolled(lv_event_t *e)
{
	lv_obj_t *list = lv_event_get_current_target(e);

	/* Not that of a list in the list */
	if (lv_event_get_target(e) != list)
		return;
	if (begin(list, SURFACE_NEEDED) && show() && same_ground()) {
		if (s.across != lv_obj_get_scroll_x(list))
			forget();
		s.across = lv_obj_get_scroll_x(list);
		follow(s.h);
	}
	if (s.list == list)
		s.scrolled = s.told = true;
}

static void gone(lv_event_t *e)
{
	if (s.list != lv_event_get_target(e))
		return;
	/* The view goes with the list */
	s.view = NULL;
	end();
}

/* Note what LVGL is told to draw again, unless it is only that the list has moved */
static void changed(lv_event_t *e)
{
	const lv_area_t *area = lv_event_get_param(e);
	int32_t top;
	lv_area_t at, *to;

	if (!s.picture || s.own || drawing)
		return;
	lv_obj_get_coords(s.list, &at);
	if (!meet(area, &at))
		return;
	if (inside(&at, area, 0)) {
		if (!s.told || !inside(area, &at, 0)) {
			forget();
			s.pixels += (uint32_t)(s.w * s.h);
		}
		s.told = false;
		return;
	}
	top = lv_obj_get_scroll_y(s.list);
	at = (lv_area_t){ LV_MAX(area->x1 - at.x1, 0), area->y1 - at.y1 + top,
			  LV_MIN(area->x2 - at.x1, s.w - 1), area->y2 - at.y1 + top };
	for (unsigned i = 0; i < s.count; i++) {
		if (inside(&at, &s.changes[i], 0))
			return;
	}
	if (s.count < CHANGES) {
		s.changes[s.count++] = at;
		return;
	}
	to = &s.changes[CHANGES - 1];
	to->x1 = LV_MIN(to->x1, at.x1);
	to->y1 = LV_MIN(to->y1, at.y1);
	to->x2 = LV_MAX(to->x2, at.x2);
	to->y2 = LV_MAX(to->y2, at.y2);
}

/* A frame starts: bring the picture up to date */
static void update(lv_event_t *e)
{
	(void)e;
	if (!s.view || !s.picture)
		return;
	/* What this moves is told, too; that of the last step has been */
	s.told = false;
	lv_obj_update_layout(s.list);
	if (!s.picture)
		return;
	if (!same_ground())
		return;
	for (unsigned i = 0; i < s.count; i++) {
		const lv_area_t *c = &s.changes[i];
		int32_t from = LV_MAX(c->y1, s.from), to = LV_MIN(c->y2 + 1, s.to);

		if (from >= to)
			continue;
		draw(from, to, c->x1, c->x2);
		s.pixels += (uint32_t)((to - from) * (c->x2 - c->x1 + 1));
	}
	s.count = 0;
	follow(s.h);
	s.busy = s.pixels >= (uint32_t)(s.w * s.h) / 2 ? s.busy + 1 : 0;
	s.pixels = 0;
	if (s.busy == BUSY_FRAMES)
		refuse();
}

static void draws(lv_event_t *e)
{
	drawing = lv_event_get_code(e) == LV_EVENT_RENDER_START;
}

static bool registered(lv_obj_t *obj)
{
	for (uint32_t i = 0; i < lv_obj_get_event_count(obj); i++) {
		if (lv_event_dsc_get_cb(lv_obj_get_event_dsc(obj, i)) == scrolled)
			return true;
	}
	return false;
}

void gui_scroll_touch(lv_obj_t *obj, bool moves)
{
	while (obj && !registered(obj))
		obj = lv_obj_get_parent(obj);
	if (!obj || !(lv_obj_get_scroll_top(obj) > 0 || lv_obj_get_scroll_bottom(obj) > 0))
		return;
	if (begin(obj, moves ? SURFACE_NEEDED : SURFACE_SPARE) && !s.view)
		(void)gui_defer(ahead, &s);
}

void scroll_init(lv_display_t *display)
{
	lv_display_add_event_cb(display, changed, LV_EVENT_INVALIDATE_AREA, NULL);
	lv_display_add_event_cb(display, update, LV_EVENT_REFR_START, NULL);
	lv_display_add_event_cb(display, draws, LV_EVENT_RENDER_START, NULL);
	lv_display_add_event_cb(display, draws, LV_EVENT_RENDER_READY, NULL);
}

bool gui_scroll_picture(lv_obj_t *list)
{
	return lv_obj_add_event_cb(list, gone, LV_EVENT_DELETE, NULL) &&
	       lv_obj_add_event_cb(list, scrolled, LV_EVENT_SCROLL, NULL);
}
