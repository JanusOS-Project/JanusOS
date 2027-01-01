// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * A Gauge (loader/gauge.h): the shape goes where its value is, in a motion that only a page in
 * sight has. A ring opens from empty, once the page is really drawn: the pictures of a slide are
 * drawn before that, and have it empty.
 */
#include "loader/gauge.h"

#include "core/core.h"
#include "gui/motion.h"
#include "loader/shape.h"

/* A change of the value, and a ring that opens, in ms */
#define MOVE_MS 300
#define OPEN_MS 900

struct gauge {
	struct shape shape;
	struct gui_motion motion;
	struct gauge_ends ends;
	int32_t value;
	/* The page is being built: nothing moves yet */
	bool building;
	bool animated;
	/* A ring that has not been seen yet, and is empty */
	bool closed;
};

static void frame(void *owner, int32_t part, bool final)
{
	struct gauge *g = owner;

	/* On a page that is not in sight any more it is where it goes to at once */
	if (!final && !lv_obj_is_visible(g->shape.obj)) {
		gui_motion_finish(&g->motion);
		return;
	}
	shape_show(&g->shape, part, g->motion.target);
}

static void go(struct gauge *g, uint32_t ms)
{
	int32_t part = shape_part(g->value, g->ends.min, g->ends.max);

	if (!g->animated || gui_dark() || !lv_obj_is_visible(g->shape.obj))
		ms = 0;
	gui_motion_to(&g->motion, part, ms, frame, g);
}

/* The first step after a ring was drawn empty: into a frame, or into a picture of its page, which
 * is hidden, and goes on waiting */
static void opens(void *owner, int32_t now, bool final)
{
	struct gauge *g = owner;

	(void)now;
	(void) final;
	gui_motion_stop(&g->motion);
	if (!lv_obj_is_visible(g->shape.obj))
		return;
	g->closed = false;
	go(g, OPEN_MS);
}

static void event(lv_event_t *e)
{
	struct gauge *g = lv_event_get_user_data(e);

	switch (lv_event_get_code(e)) {
	case LV_EVENT_DRAW_MAIN:
		/* LVGL draws: what moves does so from its first step on, after this frame */
		if (g->closed && !g->motion.active)
			(void)gui_motion_run(&g->motion, opens, g);
		shape_draw(&g->shape, lv_event_get_layer(e));
		break;
	case LV_EVENT_DELETE:
		gui_motion_stop(&g->motion);
		lv_free(g);
		break;
	default:
		break;
	}
}

static void changed(struct gauge *g)
{
	if (!g->building && !g->closed)
		go(g, MOVE_MS);
}

static void value_changed(lv_observer_t *observer, lv_subject_t *subject)
{
	struct gauge *g = lv_observer_get_user_data(observer);

	g->value = lv_subject_get_int(subject);
	changed(g);
}

static void most_changed(lv_observer_t *observer, lv_subject_t *subject)
{
	struct gauge *g = lv_observer_get_user_data(observer);

	g->ends.max = lv_subject_get_int(subject);
	changed(g);
}

bool gauge_ends(const struct page_plan *plan, const struct ui_node *node, struct gauge_ends *ends)
{
	const struct ui_field *min = ui_field(node, UI_MIN), *max = ui_field(node, UI_MAX);

	*ends = (struct gauge_ends){ .min = min ? min->number : 0,
				     .max = max ? max->number : UI_SHAPE_MAX };
	if (!ui_field(node, UI_MAX_BIND))
		return true;
	ends->most = plan_bound(plan, node, UI_MAX_BIND, PLAN_NUMBER);
	return ends->most != NULL;
}

lv_obj_t *gauge_create(lv_obj_t *parent)
{
	lv_obj_t *obj = lv_obj_create(parent);

	if (obj)
		shape_reset(obj);
	return obj;
}

bool gauge_attach(const struct page_plan *plan, const struct ui_node *node, lv_obj_t *obj)
{
	const struct ui_field *animated = ui_field(node, UI_ANIMATED);
	lv_subject_t *subject = plan_bound(plan, node, UI_BIND, PLAN_NUMBER);
	struct gauge_ends ends;
	struct gauge *g;

	if (!subject || !gauge_ends(plan, node, &ends))
		return false;
	g = lv_malloc_zeroed(sizeof(*g));
	if (!g)
		return false;
	shape_init(&g->shape, obj, node);
	g->ends = ends;
	g->animated = !animated || animated->number;
	g->closed = g->shape.ring && g->animated;
	g->building = true;
	/* The first to be told of the deletion, by which it goes */
	if (!lv_obj_add_event_cb(obj, event, LV_EVENT_ALL, g)) {
		lv_free(g);
		return false;
	}
	/* Each says at once what it has, the maximum first, and then the shape is there */
	if ((ends.most && !lv_subject_add_observer_obj(ends.most, most_changed, obj, g)) ||
	    !lv_subject_add_observer_obj(subject, value_changed, obj, g))
		return false;
	g->building = false;
	if (!g->closed)
		go(g, 0);
	return true;
}
