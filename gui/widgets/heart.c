// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The element of a heart that beats, for pages:
 *
 *   <Heart bind="now.pace"      beats a minute, 0 for a heart at rest
 *          beating="0xff2d46"   its color while it beats
 *          resting="0x5c1019"   and while it does not
 *          width="104"/>        how wide it is as it is largest; it is in the middle
 *
 * It draws black around the heart, so the page has to be black there. Where the heart is in its
 * beat is worked out from the time as a frame begins (gui/heartbeat.h). Frames are asked for only
 * while it swells and shrinks, which is about half of the beat; until the next beat one timer
 * waits. Out of sight or in the dark neither goes on, and the next time it is drawn it is where it
 * would have been.
 */
#include "core/core.h"
#include "gui/compositor.h"
#include "gui/gui.h"
#include "gui/heartbeat.h"
#include "gui/motion.h"
#include "gui/still.h"
#include "loader/loader.h"
#include "widgets/heart_shape.h"

#include <stdlib.h>
#include <string.h>

/* How wide it is at rest, in percent of what it is at most */
#define REST_PERCENT 84
/* A smaller change is not worth a frame, in 1/HEART_PX px of its width */
#define STEP (HEART_PX / 4)

struct heart {
	lv_obj_t *obj;
	struct heartbeat beat;
	struct heart_shape shape;
	/* How wide it was last drawn, in 1/HEART_PX px, and whether in the color of one beating */
	int32_t width;
	bool lit;
	uint32_t beating, resting;
	struct gui_motion motion;
	/* To the next beat, paused while there is none to wait for */
	lv_timer_t *next;
	/* Where its middle was as it was drawn, in px of the layer */
	int32_t x, y;
};

static bool seen(const struct heart *h)
{
	return !gui_dark() && lv_obj_is_visible(h->obj);
}

/* The box of the heart on the screen, around the middle of the element */
static lv_area_t box_of(const struct heart *h)
{
	struct heart_box box = heart_shape_box(&h->shape);
	lv_area_t a;
	int32_t x, y;

	lv_obj_get_coords(h->obj, &a);
	x = a.x1 + lv_area_get_width(&a) / 2;
	y = a.y1 + lv_area_get_height(&a) / 2;
	lv_area_set(&a, x + box.x1, y + box.y1, x + box.x2, y + box.y2);
	return a;
}

/* Have the larger of the old and the new one drawn again */
static void show(struct heart *h, int32_t swell, bool lit)
{
	int32_t most = lv_obj_get_width(h->obj) * HEART_PX, rest = most * REST_PERCENT / 100;
	int32_t width = rest + (int32_t)((int64_t)(most - rest) * swell / HEARTBEAT_ONE);
	lv_area_t before, after;

	width -= width % STEP;
	if (width == h->width && lit == h->lit)
		return;
	gui_still_changed(h->obj);
	before = box_of(h);
	if (lit != h->lit || !h->width)
		heart_shape_color(&h->shape, lit ? h->beating : h->resting);
	heart_shape_size(&h->shape, width);
	after = box_of(h);
	h->lit = lit;
	h->width = width;
	after.x1 = LV_MIN(after.x1, before.x1);
	after.y1 = LV_MIN(after.y1, before.y1);
	after.x2 = LV_MAX(after.x2, before.x2);
	after.y2 = LV_MAX(after.y2, before.y2);
	lv_obj_invalidate_area(h->obj, &after);
}

static void frame(void *owner, int32_t now, bool final);

/* What is to be seen now, and how it goes on */
static void update(struct heart *h)
{
	struct heartbeat_now at = heartbeat_at(&h->beat, lv_tick_get());

	show(h, at.swell, at.beats_on && !h->beat.last);
	if (!at.beats_on || at.rest_ms || !seen(h))
		gui_motion_stop(&h->motion);
	else if (!h->motion.active)
		(void)gui_motion_run(&h->motion, frame, h);
	/* A late frame of something so small shows nowhere */
	gui_motion_calm(&h->motion, true);
	if (at.beats_on && at.rest_ms && seen(h)) {
		lv_timer_set_period(h->next, at.rest_ms);
		lv_timer_reset(h->next);
		lv_timer_resume(h->next);
	} else {
		lv_timer_pause(h->next);
	}
}

static void frame(void *owner, int32_t now, bool final)
{
	LV_UNUSED(now);
	LV_UNUSED(final);
	update(owner);
}

static void next_beat(lv_timer_t *timer)
{
	update(lv_timer_get_user_data(timer));
}

static void on_rate(lv_observer_t *observer, lv_subject_t *subject)
{
	struct heart *h = lv_obj_get_user_data(lv_observer_get_target_obj(observer));
	int32_t rate = LV_CLAMP(0, lv_subject_get_int(subject), 300);

	heartbeat_set(&h->beat, lv_tick_get(), (uint16_t)rate);
	update(h);
}

static void paint(void *user, uint16_t *to, unsigned stride, const lv_area_t *area)
{
	const struct heart *h = user;
	struct heart_box box = { area->x1 - h->x, area->y1 - h->y, area->x2 - h->x,
				 area->y2 - h->y };

	heart_shape_paint(&h->shape, to, stride, &box);
}

/* For a layer that is faded or not RGB565: about the same of LVGL's own, two circles and what is
 * below them */
static void rough(const struct heart *h, lv_layer_t *layer)
{
	const struct heart_arc *lobe = &h->shape.lobe;
	int32_t r = lobe->r / HEART_PX, dy = -lobe->y / HEART_PX, low = h->shape.down - 1;
	lv_color_t color = lv_color_hex(h->lit ? h->beating : h->resting);
	lv_draw_fill_dsc_t d;
	lv_draw_triangle_dsc_t t;

	lv_draw_fill_dsc_init(&d);
	d.radius = LV_RADIUS_CIRCLE;
	d.color = color;
	d.opa = layer->opa;
	for (int32_t at = -1; at <= 1; at += 2) {
		int32_t x = h->x + at * lobe->x / HEART_PX, y = h->y + dy;
		lv_area_t a = { x - r, y - r, x + r - 1, y + r - 1 };

		lv_draw_fill(layer, &d, &a);
	}
	lv_draw_triangle_dsc_init(&t);
	t.color = color;
	t.opa = layer->opa;
	t.p[0].x = h->x - h->shape.across * 9 / 10;
	t.p[1].x = h->x + h->shape.across * 9 / 10;
	t.p[0].y = t.p[1].y = h->y + dy + r / 2;
	t.p[2].x = h->x;
	t.p[2].y = h->y + low;
	lv_draw_triangle(layer, &t);
}

static void draw(lv_event_t *e)
{
	struct heart *h = lv_event_get_user_data(e);
	lv_layer_t *layer = lv_event_get_layer(e);
	lv_area_t area;

	/* Shown again. It is not brought up to date here: nothing may be invalidated now */
	if (h->beat.rate && !h->motion.active && lv_timer_get_paused(h->next) && seen(h))
		(void)gui_motion_run(&h->motion, frame, h);
	lv_obj_get_coords(h->obj, &area);
	h->x = area.x1 + lv_area_get_width(&area) / 2;
	h->y = area.y1 + lv_area_get_height(&area) / 2;
	area = box_of(h);
	if (!gui_rows_draw(layer, &area, paint, h))
		rough(h, layer);
}

static void sized(lv_event_t *e)
{
	struct heart *h = lv_event_get_user_data(e);

	/* LVGL has all of the element drawn again, but the heart may be wider than that was */
	h->width = 0;
	update(h);
}

static void deleted(lv_event_t *e)
{
	struct heart *h = lv_event_get_user_data(e);

	gui_motion_stop(&h->motion);
	lv_timer_delete(h->next);
	lv_free(h);
}

static lv_obj_t *create(lv_obj_t *parent)
{
	lv_obj_t *obj = lv_obj_create(parent);
	struct heart *h = obj ? lv_malloc_zeroed(sizeof(*h)) : NULL;

	if (h)
		h->next = lv_timer_create(next_beat, 1000, h);
	if (!h || !h->next || !lv_obj_add_event_cb(obj, deleted, LV_EVENT_DELETE, h)) {
		if (h && h->next)
			lv_timer_delete(h->next);
		lv_free(h);
		if (obj)
			lv_obj_delete(obj);
		return NULL;
	}
	lv_timer_pause(h->next);
	h->obj = obj;
	h->beating = h->resting = 0xff0000;
	lv_obj_remove_style_all(obj);
	lv_obj_set_clickable(obj, false);
	lv_obj_set_scrollable(obj, false);
	lv_obj_set_user_data(obj, h);
	lv_obj_add_event_cb(obj, draw, LV_EVENT_DRAW_MAIN, h);
	lv_obj_add_event_cb(obj, sized, LV_EVENT_SIZE_CHANGED, h);
	return obj;
}

static void attribute(lv_obj_t *obj, const char *name, const char *value)
{
	struct heart *h = lv_obj_get_user_data(obj);

	if (!strcmp(name, "bind")) {
		lv_subject_t *rate = loader_attr_subject(value);

		if (rate)
			(void)lv_subject_add_observer_obj(rate, on_rate, obj, NULL);
		return;
	}
	*(!strcmp(name, "beating") ? &h->beating : &h->resting) =
		(uint32_t)strtoul(value, NULL, 0) & 0xffffffU;
	h->width = 0;
	update(h);
}

int heart_init(void)
{
	static const char *const attributes[] = { "beating", "resting", "bind", NULL };

	return loader_add_widget("Heart", create, attributes, attribute);
}
