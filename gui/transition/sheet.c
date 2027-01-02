// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The sheet: a screen that comes up from below over another one, and goes down again, on a spring.
 *
 * A view in front of the screen that is loaded draws the pictures of both in one pass, as a slide
 * does (slide.c). The screen a motion leads to is loaded as soon as that is known, with the view in
 * front of it: a press then finds it, long before the pictures are where they go.
 *
 * The sheet's picture need not be there as it begins to come: it is drawn from the top down, always
 * as far as it is in sight, so that a finger that draws it up does not wait for the rest.
 *
 * The screen below gets dark as the sheet covers it, by the sheet's place alone: the same up and
 * down, on the spring and under a finger.
 */
#include "compositor/still.h"
#include "osal/log.h"
#include "osal/mem.h"
#include "transition/run.h"

LOG_MODULE_DECLARE(gui, CONFIG_JANUS_GUI_LOG_LEVEL);

/* The spring: how long about one swing takes, and how much it is damped, 100 for no swing at all.
 * It gets to the end in 0.4 s, with a little speed left */
#define RESPONSE_MS 460
#define DAMPING_PCT 88
/* Of them in 16ths: the square of 2 pi / RESPONSE, and 4 pi * DAMPING / RESPONSE, by the second */
#define STIFFNESS (16 * 39478418LL / (RESPONSE_MS * RESPONSE_MS))
#define FRICTION  (16 * 12566LL * DAMPING_PCT / 100 / RESPONSE_MS)
/* A longer time without a frame is not made up for */
#define LONGEST_MS 250

/* The screen below is black until so much of it is free, and has all its light with half of it */
#define DARK_PX	  24
#define LIGHT_PCT 50
/* The rows of the sheet's picture that are drawn ahead with a frame, some 4 ms on the watch */
#define ROWS 32

/* The sheet's place is kept in 65536ths of a pixel */
#define PX(y)	 (((y) + 0x8000) >> 16)
#define FROM(px) ((int32_t)(px) << 16)

/* How much of the screen below shows, with the sheet's top at y */
static lv_opa_t light(const struct tr_run *r, int32_t y)
{
	int32_t all = LV_MAX(DARK_PX + 1, r->w * LIGHT_PCT / 100);

	return (lv_opa_t)(LV_CLAMP(0, y - DARK_PX, all - DARK_PX) * LV_OPA_COVER / (all - DARK_PX));
}

static void draw(lv_event_t *e)
{
	const struct tr_run *r = lv_event_get_user_data(e);
	struct gui_transform at = { .opacity = light(r, PX(r->y)) };
	struct gui_scene scene = { 0 };
	bool ok;

	lv_event_stop_processing(e);
	if (r->apart)
		return;
	lv_obj_get_coords(r->view, &at.bounds);
	ok = gui_scene_snapshot(&scene, 0, r->snap[OUT]) && gui_scene_move(&scene, 0, &at);
	lv_area_move(&at.bounds, 0, PX(r->y));
	at.opacity = LV_OPA_COVER;
	/* In its place it is all of the screen */
	at.radius = PX(r->y) ? r->radius[0] : 0;
	ok = ok && gui_scene_snapshot(&scene, 1, r->snap[IN]) && gui_scene_move(&scene, 1, &at);
	if (!ok)
		LV_LOG_ERROR("sheet: a picture is gone");
	gui_scene_compose(&scene, lv_event_get_layer(e), lv_color_black());
	gui_scene_clear(&scene);
}

/* The way of the sheet: its own height, which leaves nothing of it */
static int32_t way(const struct tr_run *r)
{
	return r->w;
}

/* What of a screen is still to be drawn into its picture, as far down as so many rows: what a
 * finger has changed of it, too. The view may be on that very screen, and is no part of it: it
 * leaves itself out */
static void renew(struct tr_run *r, int i, int32_t rows)
{
	if (!r->snap[i])
		return;
	r->apart = true;
	still_update(r->obj[i], r->snap[i], rows);
	r->apart = false;
}

/*
 * The sheet's picture as far down as it is in sight with its top at y. Once a frame some rows more
 * than before, while the sheet is low and a frame changes nothing but that: there is time for them
 * then, and none once the screen below gets darker, all of it with each frame, which the next may
 * be the first to do
 */
static void reveal(struct tr_run *r, int32_t y)
{
	int32_t rows = way(r) - y;

	if (light(r, LV_MAX(0, y - ROWS)) == LV_OPA_COVER &&
	    lv_tick_elaps(r->ahead_ms) >= CONFIG_LV_DEF_REFR_PERIOD) {
		r->ahead_ms = lv_tick_get();
		rows = LV_MAX(rows, r->rows + ROWS);
	}
	r->rows = LV_CLAMP(r->rows, rows, way(r));
	renew(r, IN, r->rows);
}

/* Whether the sheet is in its place once the motion is over */
static bool leads_up(const struct tr_run *r)
{
	return r->sliding && r->to ? r->up : !r->up;
}

/* The sheet's top that far below its place */
static void place(struct tr_run *r, int32_t y)
{
	int32_t before = PX(r->y), now;
	lv_area_t changed;

	r->y = LV_CLAMP(0, y, FROM(way(r)));
	now = PX(r->y);
	if (!r->view || now == before)
		return;
	/* On its way down it is there already, and nothing new of it is to be seen */
	if (r->sliding ? leads_up(r) : r->up)
		reveal(r, now);
	lv_obj_get_coords(r->view, &changed);
	/* The screen below changes above the sheet, too, while it gets darker or lighter */
	if (light(r, now) == light(r, before))
		changed.y1 += LV_MIN(now, before);
	gui_still_quiet(true);
	lv_obj_invalidate_area(r->view, &changed);
	gui_still_quiet(false);
}

/* A screen of the two goes, with its handlers. Its picture is still shown */
static void gone(lv_event_t *e)
{
	struct tr_run *r = lv_event_get_user_data(e);

	for (int i = 0; i < 2; i++) {
		if (r->obj[i] == lv_event_get_target(e))
			r->obj[i] = NULL;
	}
}

/* Load the screen the motion leads to, behind the view */
static void load(struct tr_run *r)
{
	lv_obj_t *to = r->obj[leads_up(r) ? IN : OUT];

	if (!to || to == lv_screen_active())
		return;
	gui_still_quiet(true);
	if (r->view)
		lv_obj_set_parent(r->view, to);
	lv_screen_load(to);
	gui_still_quiet(false);
	/* What LVGL draws again there from here on is the view's */
	for (int i = 0; i < 2; i++)
		gui_still_cover(r->obj[i], r->view != NULL);
}

/* The caller has the screen it wanted, or not, and may do as it likes with both */
static void tell(struct tr_run *r)
{
	void (*done)(void *user, bool completed) = r->done;

	r->done = NULL;
	r->serial = 0;
	if (done)
		done(r->user, r->sliding && r->to);
}

static void end(struct tr_run *r)
{
	lv_obj_t *page[2];
	gui_surface_t snap[2];

	gui_motion_stop(&r->motion);
	load(r);
	gui_still_quiet(true);
	if (r->view)
		lv_obj_delete(r->view);
	r->view = NULL;
	gui_still_quiet(false);
	for (int i = 0; i < 2; i++) {
		page[i] = r->obj[i];
		snap[i] = r->snap[i];
		if (page[i])
			lv_obj_remove_event_cb_with_user_data(page[i], gone, r);
	}
	r->active = false;
	for (int i = 0; i < 2; i++) {
		if (page[i])
			still_give(page[i], snap[i]);
		else
			gui_surface_put(snap[i]);
	}
	still_unsettle();
	tell(r);
}

static void frame(void *user, int32_t now, bool final)
{
	struct tr_run *r = user;
	uint32_t ms = LV_MIN((uint32_t)now - r->at_ms, LONGEST_MS);
	bool up = leads_up(r);
	int32_t to = up ? 0 : FROM(way(r)), y = r->y;

	(void) final;
	r->at_ms = (uint32_t)now;
	while (ms-- > 0) {
		/* The speed is in 256ths of a pixel a second */
		r->v -= (int32_t)((STIFFNESS * ((y - to) / 256) + FRICTION * r->v) / 16000);
		y += (int32_t)((int64_t)r->v * 256 / 1000);
		if (up ? y <= to : y >= to) {
			end(r);
			return;
		}
	}
	if (r->view && !up)
		renew(r, OUT, STILL_ALL);
	place(r, y);
}

/* On its own from here, at the speed it has */
static void go(struct tr_run *r, bool complete)
{
	r->sliding = true;
	r->to = complete;
	load(r);
	if (!r->view || !gui_motion_run(&r->motion, frame, r))
		end(r);
}

/* It goes to its end at once, which looks like a slow watch and is a lack of memory: say so */
static void no_motion(const char *without)
{
	struct osal_heap_stats heap = { 0 };

	(void)osal_heap_stats(&heap);
	LOG_WRN("sheet: no motion without %s, %u bytes free, %u in pictures", without,
		(unsigned int)(heap.size - heap.used), (unsigned int)gui_surface_bytes());
}

static bool pictures(struct tr_run *r)
{
	lv_area_t at;

	/* The one under it first: what is there for it already does not go for want of room then */
	for (int i = OUT; i >= IN; i--) {
		r->snap[i] = still_take(r->obj[i], i == IN ? r->rows : STILL_ALL);
		if (!r->snap[i])
			r->snap[i] = gui_capture(r->obj[i], LV_COLOR_FORMAT_RGB565);
	}
	if (!r->snap[IN] || !r->snap[OUT]) {
		no_motion(r->snap[IN] ? "the picture under it" : "its picture");
		return false;
	}
	lv_obj_get_coords(lv_screen_active(), &at);
	gui_still_quiet(true);
	r->view = tr_view(lv_screen_active(), &at, draw, r);
	gui_still_quiet(false);
	if (!r->view)
		no_motion("a view");
	for (int i = 0; i < 2 && r->view; i++)
		gui_still_cover(r->obj[i], true);
	return r->view != NULL;
}

/* The sheet on its way over that screen, or NULL */
static struct tr_run *under_way(const lv_obj_t *sheet, const lv_obj_t *under)
{
	struct tr_run *r = NULL;

	while ((r = tr_next(r)) != NULL) {
		if (r->kind == TR_KIND_SHEET && r->obj[IN] == sheet && r->obj[OUT] == under)
			break;
	}
	return r;
}

struct tr_run *tr_sheet(lv_obj_t *sheet, lv_obj_t *under, bool up, int32_t radius,
			unsigned int flags, void (*done)(void *user, bool completed), void *user)
{
	struct tr_run *r;

	if (!sheet || !under || sheet == under ||
	    (lv_screen_active() != sheet && lv_screen_active() != under))
		return NULL;
	r = under_way(sheet, under);
	if (r) {
		tr_renumber(r);
	} else {
		r = tr_claim(sheet, under);
		if (!r)
			return NULL;
		r->kind = TR_KIND_SHEET;
		r->w = lv_obj_get_height(sheet);
		r->y = up ? FROM(r->w) : 0;
		r->rows = up ? 0 : r->w;
		r->radius[0] = radius;
		for (int i = 0; i < 2; i++)
			lv_obj_add_event_cb(r->obj[i], gone, LV_EVENT_DELETE, r);
		(void)pictures(r);
		/* One that no finger has moved starts as if a frame ago: what a frame shows is seen
		 * when the panel has it */
		r->at_ms = lv_tick_get() - (flags & TR_DRAG ? 0 : CONFIG_LV_DEF_REFR_PERIOD);
	}
	r->up = up;
	r->done = done;
	r->user = user;
	r->grabbed = r->y;
	if (flags & TR_DRAG) {
		gui_motion_stop(&r->motion);
		r->sliding = false;
	} else {
		go(r, true);
	}
	return r->active ? r : NULL;
}

int32_t tr_sheet_top(void)
{
	struct tr_run *r = NULL;

	while ((r = tr_next(r)) != NULL) {
		if (r->kind == TR_KIND_SHEET)
			return PX(r->y);
	}
	return -1;
}

int32_t tr_behind(const struct tr_run *r, lv_point_t at)
{
	if (!tr_serial(r) || r->kind != TR_KIND_SHEET || !r->up)
		return 0;
	return LV_MAX(0, PX(r->grabbed) - at.y);
}

void tr_sheet_drag(struct tr_run *r, int32_t p)
{
	int32_t moved = (int32_t)((int64_t)FROM(way(r)) * p / TR_ONE);

	place(r, r->grabbed + (r->up ? -moved : moved));
}

void tr_sheet_fling(struct tr_run *r, bool complete, int32_t velocity)
{
	r->v = (r->up ? -1 : 1) * (int32_t)((int64_t)way(r) * velocity * 256 / TR_ONE);
	r->at_ms = lv_tick_get();
	go(r, complete);
}

void tr_sheet_finish(struct tr_run *r)
{
	end(r);
}

void tr_sheet_settle(struct tr_run *r)
{
	tell(r);
}
