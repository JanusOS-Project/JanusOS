// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The slide, with images of the pages. When a transition starts, it takes the stills of both boxes
 * (gui/still.h), and captures one that has none; the real ones are hidden, and two images, placed
 * where the boxes are, carry the motion, so a frame only moves two images however busy the pages
 * are. An opaque box is captured in RGB565, any other with alpha. The stills go back at the end.
 *
 * Two opaque images always hide the place of the boxes between them. A view of that place lies in
 * front of them then and draws both in one pass, so that a frame writes each pixel once. Drawn by
 * LVGL, one after the other on what is behind, they take longer than a scan on the watch.
 *
 * A press must find the page a slide leads to, while the slide still runs. It is over for its
 * caller then: the page is shown, in its place, under the view, and takes the press. Nothing on
 * the screen jumps for it: the view and the pictures stay, and go the rest of the way. If the
 * press becomes the next slide, that one takes over the pictures and what is left of their way, so
 * the pages stay side by side as one strip, however fast the swipes follow one another.
 */
#include "gui/measure.h"
#include "compositor/still.h"
#include "transition/run.h"

#include <stdlib.h>
#include <string.h>

#if !LV_USE_SNAPSHOT
#error "transitions need CONFIG_LV_USE_SNAPSHOT"
#endif

/* A page a slide has had, and its picture, to give back */
struct had {
	lv_obj_t *page;
	gui_surface_t snap;
};

static gui_surface_t capture(lv_obj_t *obj)
{
	lv_color_format_t cf = lv_obj_get_style_bg_opa(obj, LV_PART_MAIN) == LV_OPA_COVER ?
				       LV_COLOR_FORMAT_RGB565 :
				       LV_COLOR_FORMAT_ARGB8888;

	return gui_capture(obj, cf);
}

/* An image of a box, where the box is; it takes no input */
static lv_obj_t *stand_in(lv_obj_t *obj, const lv_draw_buf_t *snap)
{
	lv_obj_t *img = lv_image_create(lv_obj_get_parent(obj));

	if (!img)
		return NULL;
	lv_obj_set_ignore_layout(img, true);
	lv_obj_set_clickable(img, false);
	lv_image_set_src(img, snap);
	lv_obj_set_pos(img, lv_obj_get_x(obj), lv_obj_get_y(obj));
	return img;
}

/* What the view shows: the images where they are, instead of its own background */
static void draw_view(lv_event_t *e)
{
	const struct tr_run *r = lv_event_get_user_data(e);
	const lv_obj_t *img[] = { r->third, r->img[OUT], r->img[IN] };
	const gui_surface_t snap[] = { r->third_snap, r->snap[OUT], r->snap[IN] };
	lv_layer_t *layer = lv_event_get_layer(e);
	struct gui_scene scene = { 0 };
	unsigned int n = 0;

	lv_event_stop_processing(e);
	/* The incoming one is on top */
	for (int i = 0; i < 3; i++) {
		struct gui_transform at = { .opacity = LV_OPA_COVER };

		if (!img[i])
			continue;
		lv_obj_get_coords(img[i], &at.bounds);
		if (!gui_scene_snapshot(&scene, n, snap[i]) || !gui_scene_move(&scene, n, &at))
			LV_LOG_ERROR("transition: a picture is gone");
		n++;
	}
	gui_scene_compose(&scene, layer, lv_color_black());
	gui_scene_clear(&scene);
}

/* The view, for two boxes in the same place that hide it; none without memory for it */
static lv_obj_t *view(struct tr_run *r)
{
	lv_obj_t *parent = lv_obj_get_parent(r->obj[IN]);
	lv_area_t in, out, there;

	lv_obj_get_coords(r->obj[IN], &in);
	lv_obj_get_coords(r->obj[OUT], &out);
	if (parent != lv_obj_get_parent(r->obj[OUT]) || in.x1 != out.x1 || in.y1 != out.y1 ||
	    in.x2 != out.x2 || in.y2 != out.y2)
		return NULL;
	for (int i = 0; i < 2; i++) {
		if (gui_surface_image(r->snap[i])->header.cf != LV_COLOR_FORMAT_RGB565)
			return NULL;
	}
	there.x1 = lv_obj_get_x(r->obj[IN]);
	there.y1 = lv_obj_get_y(r->obj[IN]);
	there.x2 = there.x1 + lv_area_get_width(&in) - 1;
	there.y2 = there.y1 + lv_area_get_height(&in) - 1;
	return tr_view(parent, &there, draw_view, r);
}

/* The time from when a frame is drawn until it is seen, about a refresh */
#define AHEAD_MS CONFIG_LV_DEF_REFR_PERIOD

/* How far the outgoing page is to the right of its place; the others are beside it */
static int32_t shift(const struct tr_run *r)
{
	int32_t gone = (int64_t)r->w * r->p / TR_ONE;

	return LV_CLAMP(-r->w, r->off - r->side * gone, r->w);
}

/* Put the pages, or their images, where the progress and the rest of a slide before have them */
static void place(struct tr_run *r)
{
	int32_t dx[2] = { [OUT] = shift(r) };

	dx[IN] = dx[OUT] + r->side * r->w;
	for (int i = 0; i < 2; i++) {
		if (r->view)
			lv_obj_set_pos(r->img[i], r->at.x + dx[i], r->at.y);
		else if (r->img[IN])
			lv_obj_set_pos(r->img[i], lv_obj_get_x(r->obj[i]) + dx[i],
				       lv_obj_get_y(r->obj[i]));
		else
			lv_obj_set_style_translate_x(r->obj[i], r->offset[i] + dx[i], 0);
	}
	if (r->third)
		lv_obj_set_pos(r->third, r->at.x + dx[OUT] - r->side * r->w, r->at.y);
}

static void drop_third(struct tr_run *r)
{
	if (r->third)
		lv_obj_delete(r->third);
	gui_surface_put(r->third_snap);
	r->third = NULL;
	r->third_snap = 0;
}

/* The images go; the pictures they showed are left to give back */
static void release_images(struct tr_run *r, struct had had[2])
{
	gui_still_quiet(true);
	if (r->view != NULL)
		lv_obj_delete(r->view);
	r->view = NULL;
	drop_third(r);
	for (int i = 0; i < 2; i++) {
		if (r->img[i] != NULL)
			lv_obj_delete(r->img[i]);
		had[i] = (struct had){ r->obj[i], r->snap[i] };
		r->img[i] = NULL;
		r->snap[i] = 0;
	}
	gui_still_quiet(false);
}

static void give_back(const struct had had[2])
{
	for (int i = 0; i < 2; i++)
		still_give(had[i].page, had[i].snap);
	still_unsettle();
}

/* A page that pictures only look at goes: another object may have its address next */
static void page_gone(lv_event_t *e)
{
	struct tr_run *r = lv_event_get_user_data(e);

	for (int i = 0; i < 2; i++) {
		if (r->obj[i] == lv_event_get_target(e))
			r->obj[i] = NULL;
	}
}

/* The pictures go, at the end of their way or because they are in the way of something else */
static void end_rest(struct tr_run *r)
{
	struct had had[2];

	gui_motion_stop(&r->rest);
	for (int i = 0; i < 2; i++) {
		if (r->obj[i])
			lv_obj_remove_event_cb_with_user_data(r->obj[i], page_gone, r);
	}
	release_images(r, had);
	r->active = false;
	give_back(had);
}

static void rest_frame(void *user, int32_t value, bool final)
{
	struct tr_run *r = user;

	r->off = value;
	/* A page put away from under them has not made room for its own picture */
	if (r->kind == TR_KIND_REST && (final || !r->obj[OUT] || lv_obj_is_hidden(r->obj[OUT]))) {
		end_rest(r);
		return;
	}
	/* What a finger has changed of the page shows in the picture in front of it */
	if (r->kind == TR_KIND_REST)
		still_update(r->obj[OUT], r->snap[OUT], STILL_ALL);
	place(r);
	if (final)
		drop_third(r);
}

/* Have what is `off` px from its place go there, on from its speed in px a second */
static void rest(struct tr_run *r, int32_t off, int32_t velocity)
{
	uint32_t ms = (uint64_t)CONFIG_JANUS_TR_SLIDE_MS * LV_ABS(off) / r->w;

	r->off = off;
	gui_motion_set(&r->rest, off, velocity);
	gui_motion_to(&r->rest, 0, ms, rest_frame, r);
}

/*
 * The slide is over for its caller: the page it ended at, or is to, is the one shown, and done may
 * start the next transition. Pictures that are not in their places yet go on, under no one's name
 */
static void conclude(struct tr_run *r, bool completed, int32_t velocity)
{
	void (*done)(void *user, bool completed) = r->done;
	void *user = r->user;
	lv_obj_t *shown = r->obj[completed ? IN : OUT], *other = r->obj[completed ? OUT : IN];
	struct had had[2];
	int32_t off = 0;

	if (!r->img[IN]) {
		for (int i = 0; i < 2; i++)
			lv_obj_set_style_translate_x(r->obj[i], r->offset[i], 0);
	}
	/* Presses that come faster than the pages can move leave them no more than a page behind */
	if (r->view)
		off = LV_CLAMP(-r->w, shift(r) + (completed ? r->side * r->w : 0), r->w);
	if (r->rest.active)
		velocity += r->rest.velocity;
	gui_still_quiet(true);
	lv_obj_set_hidden(other, true);
	lv_obj_set_hidden(shown, false);
	gui_still_quiet(false);
	if (off == 0) {
		gui_motion_stop(&r->rest);
		release_images(r, had);
		r->active = false;
	} else {
		gui_still_cover(shown, true);
		if (completed) {
			lv_obj_t *img = r->img[IN];
			gui_surface_t snap = r->snap[IN];

			r->img[IN] = r->img[OUT];
			r->snap[IN] = r->snap[OUT];
			r->img[OUT] = img;
			r->snap[OUT] = snap;
			r->side = -r->side;
			/* Out of sight: the pages come from the side of the one that went out */
			drop_third(r);
		}
		r->obj[OUT] = shown;
		r->obj[IN] = other;
		for (int i = 0; i < 2; i++)
			lv_obj_add_event_cb(r->obj[i], page_gone, LV_EVENT_DELETE, r);
		r->kind = TR_KIND_REST;
		r->serial = 0;
		r->p = 0;
		/* What was left of a slide before is on its way there already */
		if (!r->rest.active || off != r->off)
			rest(r, off, velocity);
		place(r);
	}
	/* Its owner says which pages are wanted from here on, and may delete the other */
	if (done != NULL)
		done(user, completed);
	if (off == 0)
		give_back(had);
}

static void slide_frame(void *user, int32_t value, bool final)
{
	struct tr_run *r = user;

	r->p = LV_CLAMP(0, value, TR_ONE);
	place(r);
	if (final)
		conclude(r, r->p == TR_ONE, 0);
}

/* Go the rest of the way to `to`, at half as much again as its average speed at least at first */
static void slide(struct tr_run *r, int32_t to, int32_t velocity)
{
	uint32_t ms = (uint64_t)CONFIG_JANUS_TR_SLIDE_MS * abs(to - r->p) / TR_ONE;
	int32_t least = ms ? (to - r->p) * 1500 / (int32_t)ms : 0;

	r->sliding = true;
	r->to = to;
	if (to > r->p ? velocity < least : velocity > least)
		velocity = least;
	/*
	 * One that no finger has moved starts as if a frame ago: what a frame shows is seen when
	 * the panel has it, and the first would show the pages where they are already
	 */
	if (r->p == 0 && to && ms > 2 * AHEAD_MS) {
		r->p = velocity * AHEAD_MS / 1000;
		ms -= AHEAD_MS;
		place(r);
	}
	gui_motion_set(&r->motion, r->p, velocity);
	gui_motion_to(&r->motion, to, ms, slide_frame, r);
}

/* The pictures still on their way to the page out, where a view on the same boxes shows them */
static struct tr_run *resting(lv_obj_t *out)
{
	struct tr_run *r = NULL;

	while ((r = tr_next(r)) != NULL) {
		if (r->kind == TR_KIND_REST && lv_obj_get_parent(r->view) == lv_obj_get_parent(out))
			break;
	}
	return r;
}

/* The picture of a page that is the next slide's now, and with it the page */
static gui_surface_t pass_on(struct tr_run *old, int which)
{
	gui_surface_t snap = old->snap[which];

	lv_obj_remove_event_cb_with_user_data(old->obj[which], page_gone, old);
	gui_still_cover(old->obj[which], false);
	still_update(old->obj[which], snap, STILL_ALL);
	old->obj[which] = NULL;
	old->snap[which] = 0;
	return snap;
}

/*
 * Take over from the pictures a slide before has left on their way, and how far they are from their
 * places: the page out is the one they lead to. The page in may be beside it already. What is
 * beside it on the other side is the third, to go out of sight as the pages move
 */
static void take_over(struct tr_run *r, struct tr_run *old)
{
	if (old->obj[OUT] == r->obj[OUT]) {
		r->snap[OUT] = pass_on(old, OUT);
		if (old->side != r->side) {
			r->third_snap = old->snap[IN];
			old->snap[IN] = 0;
		} else {
			r->third_snap = old->third_snap;
			old->third_snap = 0;
			if (old->obj[IN] == r->obj[IN])
				r->snap[IN] = pass_on(old, IN);
		}
		r->off = old->off;
		r->rest.velocity = old->rest.velocity;
	}
	end_rest(old);
}

struct tr_run *tr_start(lv_obj_t *in, lv_obj_t *out, enum tr_from from, unsigned int flags,
			void (*done)(void *user, bool completed), void *user)
{
	struct tr_run *r, *old;
	struct had had[2];
	int32_t off;

	r = in == NULL || out == NULL || in == out ? NULL : tr_claim(in, out);
	if (!r)
		return NULL;
	r->side = from == TR_FROM_RIGHT ? 1 : -1;
	r->done = done;
	r->user = user;
	old = resting(out);
	if (old)
		take_over(r, old);
	/* The page in covers what the page out leaves on its side, the third the other */
	if (r->off * r->side <= 0)
		drop_third(r);
	gui_still_quiet(true);
	/* Both, before a picture of one may need the room of the other's still */
	for (int i = 0; i < 2; i++) {
		if (!r->snap[i])
			r->snap[i] = still_take(r->obj[i], STILL_ALL);
	}
	for (int i = 0; i < 2; i++) {
		lv_obj_t *obj = r->obj[i];

		r->offset[i] = lv_obj_get_style_translate_x(obj, 0);
		lv_obj_set_hidden(obj, false);
		if (!r->snap[i])
			r->snap[i] = capture(obj);
		if (!r->snap[i] && r->third_snap) {
			drop_third(r);
			r->snap[i] = capture(obj);
		}
	}
	for (int i = 0; i < 2; i++) {
		if (!r->snap[i])
			break;
		r->img[i] = stand_in(r->obj[i], gui_surface_image(r->snap[i]));
		if (!r->img[i])
			break;
	}
	if (!r->img[IN] || !r->img[OUT]) {
		release_images(r, had);
		give_back(had);
	} else {
		if (r->third_snap)
			r->third = stand_in(out, gui_surface_image(r->third_snap));
		for (int i = 0; i < 2; i++)
			lv_obj_set_hidden(r->obj[i], true);
		lv_obj_move_foreground(r->img[IN]);
		r->view = view(r);
	}
	gui_still_quiet(false);
	/* A page's width; and its place, the same for both where there is a view */
	r->w = lv_obj_get_width(in);
	r->at.x = lv_obj_get_x(out);
	r->at.y = lv_obj_get_y(out);
	if (!r->third || !r->view)
		drop_third(r);
	off = r->off;
	r->off = 0;
	/* Rather in its place at once than with nothing beside it */
	if (off && r->view && (r->third || off * r->side < 0))
		rest(r, off, r->rest.velocity);
	place(r);
	if (!(flags & TR_DRAG))
		slide(r, TR_ONE, 0);
	/* Without a finger the slide may have ended already, if it takes no time */
	return r->active && r->kind == TR_KIND_SLIDE ? r : NULL;
}

/* Whether a finger still has it, and what it is a transition of */
static bool dragged(const struct tr_run *r, enum tr_kind kind)
{
	return r != NULL && r->active && r->kind == kind && !r->sliding;
}

void tr_drag(struct tr_run *r, int32_t p)
{
	if (dragged(r, TR_KIND_SHEET))
		tr_sheet_drag(r, LV_CLAMP(0, p, TR_ONE));
	if (!dragged(r, TR_KIND_SLIDE))
		return;
	r->p = LV_CLAMP(0, p, TR_ONE);
	place(r);
}

void tr_release(struct tr_run *r, bool complete)
{
	tr_fling(r, complete, 0);
}

void tr_fling(struct tr_run *r, bool complete, int32_t velocity)
{
	if (dragged(r, TR_KIND_SHEET))
		tr_sheet_fling(r, complete, velocity);
	else if (dragged(r, TR_KIND_SLIDE))
		slide(r, complete ? TR_ONE : 0, velocity);
}

void tr_finish(struct tr_run *r)
{
	if (!r || !r->active)
		return;
	if (r->kind == TR_KIND_REST) {
		end_rest(r);
		return;
	}
	if (r->kind == TR_KIND_FADE) {
		tr_fade_finish(r);
		return;
	}
	if (r->kind == TR_KIND_ZOOM) {
		tr_zoom_finish(r);
		return;
	}
	if (r->kind == TR_KIND_SHEET) {
		tr_sheet_finish(r);
		return;
	}
	gui_motion_stop(&r->motion);
	gui_motion_stop(&r->rest);
	r->off = 0;
	/* Where it was sliding to; a drag never let go did not happen */
	r->p = r->sliding ? r->to : 0;
	conclude(r, r->p == TR_ONE, 0);
}

void tr_settle(struct tr_run *r)
{
	int32_t velocity;

	if (!r || !r->active || !r->serial)
		return;
	if (r->kind == TR_KIND_SHEET && r->sliding) {
		tr_sheet_settle(r);
		return;
	}
	/* Only pictures can go on without their pages */
	if (r->kind != TR_KIND_SLIDE || !r->sliding || !r->view) {
		tr_finish(r);
		return;
	}
	velocity = -r->side * (int32_t)((int64_t)r->motion.velocity * r->w / TR_ONE);
	gui_motion_stop(&r->motion);
	conclude(r, r->to == TR_ONE, velocity);
}
