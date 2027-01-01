// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The element of a breathing session, for pages:
 *
 *   <Breath bind="session.start"         the uptime at which the session began, in ms
 *           minutesBind="session.length" its minutes, 0 while none runs
 *           petal="92"                   the radius of an open circle, in px
 *           restPetal="48" restY="-51"   the flower where no session runs: its radius, and how
 *                                        far below the middle of the element it is
 *     <Label .../>                       comes and goes with each word (gui/breath.h)
 *   </Breath>
 *
 * Without minutesBind it is the flower at rest and nothing else. It draws black around the flower,
 * so the page has to be black there. What it shows is worked out from the uptime as a frame
 * begins. Frames are asked for only while a session runs and the element is in sight: as soon as
 * it is not, the motion ends, and the next time it is drawn it goes on. Of a frame that changes
 * nothing, as between coming to the middle and the first breath, nothing is drawn.
 */
#include "gui/breath.h"
#include "gui/compositor.h"
#include "gui/motion.h"
#include "core/core.h"
#include "loader/loader.h"
#include "widgets/petals.h"

#include "osal/time.h"

#include <stdlib.h>
#include <string.h>

struct flower {
	lv_obj_t *obj;
	lv_subject_t *start, *minutes;
	struct breath_size size;
	/* As it was last brought up to date */
	struct breath_flower at;
	struct petals petals;
	uint8_t word;
	struct gui_motion motion;
	/* Where the middle of the element was as it was drawn, in px of the layer */
	int32_t x, y;
};

/* Shared by all, made for the first and freed with the last */
static struct petals_ink *s_ink;
static unsigned s_users;

static uint32_t minutes(const struct flower *f)
{
	int32_t n = f->start && f->minutes ? lv_subject_get_int(f->minutes) : 0;

	return n > 0 ? (uint32_t)n : 0;
}

/* The box of a flower on the screen */
static lv_area_t box_of(const struct flower *f, const struct breath_flower *at)
{
	struct petals_box box = petals_box(at);
	lv_area_t a;

	lv_obj_get_coords(f->obj, &a);
	lv_area_set(&a, a.x1 + lv_area_get_width(&a) / 2 + box.x1,
		    a.y1 + lv_area_get_height(&a) / 2 + box.y1,
		    a.x1 + lv_area_get_width(&a) / 2 + box.x2,
		    a.y1 + lv_area_get_height(&a) / 2 + box.y2);
	return a;
}

static void show(struct flower *f, const struct breath *b)
{
	struct breath_flower at;
	lv_area_t area;

	breath_flower(&at, b, &f->size);
	if (memcmp(&at, &f->at, sizeof(at))) {
		if (f->at.radius) {
			area = box_of(f, &f->at);
			lv_obj_invalidate_area(f->obj, &area);
		}
		f->at = at;
		petals_set(&f->petals, s_ink, &at);
		area = box_of(f, &at);
		lv_obj_invalidate_area(f->obj, &area);
	}
	if (b->word == f->word)
		return;
	f->word = b->word;
	for (uint32_t i = 0; i < lv_obj_get_child_count(f->obj); i++)
		lv_obj_set_style_opa(lv_obj_get_child(f->obj, (int32_t)i), f->word, 0);
}

static void frame(void *owner, int32_t now, bool final);

static void update(struct flower *f)
{
	uint32_t length = minutes(f);
	struct breath b;

	if (length)
		breath_at(&b, osal_time_ms() - (uint32_t)lv_subject_get_int(f->start), length);
	else
		breath_rest(&b);
	show(f, &b);
	if (!length || b.phase == BREATH_OVER || !lv_obj_is_visible(f->obj))
		gui_motion_stop(&f->motion);
	else if (!f->motion.active)
		(void)gui_motion_run(&f->motion, frame, f);
	gui_motion_calm(&f->motion, b.calm);
}

static void frame(void *owner, int32_t now, bool final)
{
	LV_UNUSED(now);
	LV_UNUSED(final);
	update(owner);
}

/* The start or the length has changed */
static void on_session(lv_observer_t *observer, lv_subject_t *subject)
{
	LV_UNUSED(subject);
	update(lv_obj_get_user_data(lv_observer_get_target_obj(observer)));
}

static void paint(void *user, uint16_t *to, unsigned stride, const lv_area_t *area)
{
	const struct flower *f = user;
	struct petals_box box = { area->x1 - f->x, area->y1 - f->y, area->x2 - f->x,
				  area->y2 - f->y };

	petals_paint(&f->petals, to, stride, &box);
}

/* For a layer that is faded or not RGB565: LVGL's own circles, at whole pixels */
static void circles(const struct flower *f, lv_layer_t *layer)
{
	lv_draw_rect_dsc_t d;

	lv_draw_rect_dsc_init(&d);
	d.base.layer = layer;
	d.radius = LV_RADIUS_CIRCLE;
	d.bg_opa = LV_OPA_COVER * 36 / 100;
	for (unsigned i = 0; i < BREATH_PETALS; i++) {
		int32_t r = f->at.radius >> 8;
		int32_t x = f->x + (f->at.petal[i].x >> 8), y = f->y + (f->at.petal[i].y >> 8);
		unsigned across = i > 3 ? 6 - i : i;
		lv_area_t a = { x - r, y - r, x + r - 1, y + r - 1 };

		/* A quarter, three quarters and all of the way from teal to green */
		d.bg_color = lv_color_mix(lv_color_hex(0x7ee696), lv_color_hex(0x26b2ce),
					  (uint8_t)(across * 85));
		lv_draw_rect(layer, &d, &a);
	}
}

/* What is put into it is as opaque as the word is */
static void child_added(lv_event_t *e)
{
	const struct flower *f = lv_event_get_user_data(e);

	lv_obj_set_style_opa(lv_event_get_param(e), f->word, 0);
}

static void draw(lv_event_t *e)
{
	struct flower *f = lv_event_get_user_data(e);
	lv_layer_t *layer = lv_event_get_layer(e);
	lv_area_t area;

	/* Shown again. It is not brought up to date here: nothing may be invalidated now */
	if (minutes(f) && !f->motion.active && lv_obj_is_visible(f->obj))
		(void)gui_motion_run(&f->motion, frame, f);
	lv_obj_get_coords(f->obj, &area);
	f->x = area.x1 + lv_area_get_width(&area) / 2;
	f->y = area.y1 + lv_area_get_height(&area) / 2;
	area = box_of(f, &f->at);
	if (!gui_rows_draw(layer, &area, paint, f))
		circles(f, layer);
}

static void deleted(lv_event_t *e)
{
	struct flower *f = lv_event_get_user_data(e);

	gui_motion_stop(&f->motion);
	lv_free(f);
	if (--s_users == 0) {
		lv_free(s_ink);
		s_ink = NULL;
	}
}

static lv_obj_t *create(lv_obj_t *parent)
{
	lv_obj_t *obj = lv_obj_create(parent);
	struct flower *f = obj ? lv_malloc_zeroed(sizeof(*f)) : NULL;

	if (f && !s_ink) {
		s_ink = lv_malloc(sizeof(*s_ink));
		if (s_ink)
			petals_mix(s_ink);
	}
	if (!f || !s_ink) {
		lv_free(f);
		if (obj)
			lv_obj_delete(obj);
		return NULL;
	}
	s_users++;
	f->obj = obj;
	f->size.radius = f->size.rest_radius = 92;
	lv_obj_remove_style_all(obj);
	lv_obj_set_clickable(obj, false);
	lv_obj_set_scrollable(obj, false);
	lv_obj_set_user_data(obj, f);
	lv_obj_add_event_cb(obj, draw, LV_EVENT_DRAW_MAIN, f);
	lv_obj_add_event_cb(obj, child_added, LV_EVENT_CHILD_CREATED, f);
	lv_obj_add_event_cb(obj, deleted, LV_EVENT_DELETE, f);
	update(f);
	return obj;
}

static void attribute(lv_obj_t *obj, const char *name, const char *value)
{
	struct flower *f = lv_obj_get_user_data(obj);

	if (!strcmp(name, "bind") || !strcmp(name, "minutesBind")) {
		lv_subject_t *s = loader_attr_subject(value);

		*(!strcmp(name, "bind") ? &f->start : &f->minutes) = s;
		if (s)
			lv_subject_add_observer_obj(s, on_session, obj, NULL);
		return;
	}
	*(!strcmp(name, "petal")     ? &f->size.radius :
	  !strcmp(name, "restPetal") ? &f->size.rest_radius :
				       &f->size.rest_y) = atoi(value);
	update(f);
}

int flower_init(void)
{
	static const char *const attributes[] = { "petal", "restPetal",	  "restY",
						  "bind",  "minutesBind", NULL };

	return loader_add_widget("Breath", create, attributes, attribute);
}
