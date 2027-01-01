// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The looks of a finger on an element (loader/press.h). The darker one is a style. The size is a
 * spring from 1 to the size asked for and back, past it once as it comes back. Only the drawing
 * changes, never the layout.
 *
 * What has a ground or a border shows the size by that: LVGL draws its box smaller, and what is in
 * it stays where it is and as sharp, which costs no more than to draw the element. What has none, a
 * symbol alone, is drawn into a layer of its own size and that is scaled. The layer is made and
 * freed in each frame, so there is a limit to it.
 */
#include "loader/press.h"

#include "core/core.h"
#include "gui/motion.h"
#include "gui/still.h"

#include <stdlib.h>

/* How much darker, and how much of the display may be, in percent */
#define DARKER LV_OPA_40
#define MOST   50
/* px of a layer at most, 4 bytes each, and how many times that LVGL's pool must have in one piece
 * for it: LVGL waits for a layer it has no room for */
#define LAYER_PX    (128 * 128)
#define LAYER_SPARE 4

/* The size, 1 being ONE, and the spring: how it is pulled, (2 pi / its period)^2, and held back,
 * twice its damping times 2 pi / its period, both per s. The first is as fast as it can be without
 * going past; the second goes past by a tenth of the way */
#define ONE	65536
#define STEP_MS 4
struct spring {
	int32_t pull, drag;
};
static const struct spring s_down = { .pull = 1542, .drag = 79 }; /* 0.16 s, 1 */
static const struct spring s_back = { .pull = 247, .drag = 16 }; /* 0.4 s, 0.52 */
/* Less than half a px of the largest element, and slow: at rest */
#define NEAR 96
#define SLOW 2048
/* Frames farther apart than this, in ms, are no motion */
#define GAP_MS 256

struct press {
	lv_obj_t *obj;
	struct gui_motion motion;
	/* The size under a finger, the one it goes to, where it is, and its speed a second */
	int32_t least, target, size, speed;
	uint32_t last;
	/* As drawn: what the box is smaller by on each side, or the scale of the layer */
	int32_t across, down, scale;
	bool layer;
	/* It is darkened instead, for good */
	bool dark;
};

static bool too_large(const lv_obj_t *obj)
{
	lv_display_t *display = lv_obj_get_display(obj);
	int32_t all = lv_display_get_horizontal_resolution(display) *
		      lv_display_get_vertical_resolution(display);

	return lv_obj_get_width(obj) * lv_obj_get_height(obj) > all / 100 * MOST;
}

/* ------------------------------------------------------------------ darker */

/* The object is darker while it is pressed, from here on */
static void darken(lv_obj_t *obj)
{
	static lv_style_t dark;
	static bool made;

	if (!made) {
		made = true;
		lv_style_init(&dark);
		lv_style_set_recolor(&dark, lv_color_black());
		lv_style_set_recolor_opa(&dark, DARKER);
	}
	lv_obj_add_style(obj, &dark, LV_STATE_PRESSED);
}

/* A finger goes down on the object, which looks pressed right after this: it gets the look with
 * the first one */
static void touched(lv_event_t *e)
{
	lv_obj_t *obj = lv_event_get_current_target(e);

	if (too_large(obj))
		return;
	lv_obj_remove_event_cb(obj, touched);
	darken(obj);
}

bool press_darken(lv_obj_t *obj)
{
	return lv_obj_add_event_cb(obj, touched, LV_EVENT_PRESSED | LV_EVENT_PREPROCESS, NULL);
}

void press_plain(lv_obj_t *obj)
{
	lv_obj_remove_event_cb(obj, touched);
}

/* ------------------------------------------------------------------ smaller */

/* Whether the object has something of its own to show its size by */
static bool has_box(const lv_obj_t *obj)
{
	return lv_obj_get_style_bg_opa(obj, LV_PART_MAIN) > LV_OPA_MIN ||
	       (lv_obj_get_style_border_width(obj, LV_PART_MAIN) > 0 &&
		lv_obj_get_style_border_opa(obj, LV_PART_MAIN) > LV_OPA_MIN);
}

static bool layer_fits(const lv_obj_t *obj)
{
	int32_t px = lv_obj_get_width(obj) * lv_obj_get_height(obj);
	lv_mem_monitor_t pool;

	if (px > LAYER_PX)
		return false;
	lv_mem_monitor(&pool);
	return pool.free_biggest_size >= (size_t)px * 4 * LAYER_SPARE;
}

/* Rounded, so that a box is as much smaller on one side as on the other */
static int32_t inset(const struct press *p, int32_t length)
{
	int64_t less = (int64_t)(p->size - ONE) * length;

	return (int32_t)((less + (less < 0 ? -ONE : ONE)) / (2 * ONE));
}

/* Have it drawn at its size, or without any trace of that */
static void draw(struct press *p)
{
	int32_t across, down, scale;

	if (p->layer) {
		scale = (p->size * LV_SCALE_NONE + ONE / 2) / ONE;
		if (scale == p->scale)
			return;
		gui_still_changed(p->obj);
		p->scale = scale;
		if (scale != LV_SCALE_NONE) {
			lv_obj_set_style_transform_scale(p->obj, scale, 0);
			return;
		}
		lv_obj_remove_local_style_prop(p->obj, LV_STYLE_TRANSFORM_SCALE_X, 0);
		lv_obj_remove_local_style_prop(p->obj, LV_STYLE_TRANSFORM_SCALE_Y, 0);
		return;
	}
	across = inset(p, lv_obj_get_width(p->obj));
	down = inset(p, lv_obj_get_height(p->obj));
	if (across == p->across && down == p->down)
		return;
	gui_still_changed(p->obj);
	p->across = across;
	p->down = down;
	if (across || down) {
		lv_obj_set_style_transform_width(p->obj, across, 0);
		lv_obj_set_style_transform_height(p->obj, down, 0);
		return;
	}
	lv_obj_remove_local_style_prop(p->obj, LV_STYLE_TRANSFORM_WIDTH, 0);
	lv_obj_remove_local_style_prop(p->obj, LV_STYLE_TRANSFORM_HEIGHT, 0);
}

static void frame(void *owner, int32_t now, bool final)
{
	struct press *p = owner;
	const struct spring *k = p->target < ONE ? &s_down : &s_back;
	uint32_t ms = (uint32_t)now - p->last;

	(void) final;
	for (; ms <= GAP_MS && ms >= STEP_MS; ms -= STEP_MS) {
		p->last += STEP_MS;
		p->speed +=
			((int64_t)(p->target - p->size) * k->pull - (int64_t)p->speed * k->drag) *
			STEP_MS / 1000;
		p->size += p->speed * STEP_MS / 1000;
	}
	if (ms > GAP_MS || !lv_obj_is_visible(p->obj) ||
	    (abs(p->target - p->size) < NEAR && abs(p->speed) < SLOW)) {
		gui_motion_stop(&p->motion);
		p->size = p->target;
		p->speed = 0;
	}
	draw(p);
}

static void go(struct press *p, int32_t target)
{
	p->target = target;
	if (p->motion.active)
		return;
	p->last = lv_tick_get();
	if (gui_dark() || !gui_motion_run(&p->motion, frame, p)) {
		p->size = target;
		draw(p);
	}
}

/* A finger is on it: how it shows its size, while that is still 1. False if it does not */
static bool begin(struct press *p)
{
	if (p->dark || too_large(p->obj))
		return false;
	if (p->size != ONE || p->motion.active)
		return true;
	p->layer = !has_box(p->obj);
	if (!p->layer)
		return true;
	if (!layer_fits(p->obj)) {
		p->dark = true;
		darken(p->obj);
		return false;
	}
	lv_obj_set_style_transform_pivot_x(p->obj, lv_pct(50), 0);
	lv_obj_set_style_transform_pivot_y(p->obj, lv_pct(50), 0);
	return true;
}

/* LVGL and the gesture (gui/gesture.h) say by the state whether a finger is on it: not any more as
 * soon as it scrolls something or goes too far for a tap */
static void event(lv_event_t *e)
{
	struct press *p = lv_event_get_user_data(e);
	bool pressed;

	switch (lv_event_get_code(e)) {
	case LV_EVENT_STATE_CHANGED:
		pressed = lv_obj_has_state(p->obj, LV_STATE_PRESSED);
		if (pressed != ((lv_event_get_prev_state(e) & LV_STATE_PRESSED) != 0) &&
		    (!pressed || begin(p)))
			go(p, pressed ? p->least : ONE);
		break;
	case LV_EVENT_DELETE:
		gui_motion_stop(&p->motion);
		lv_free(p);
		break;
	default:
		break;
	}
}

bool press_shrink(lv_obj_t *obj, int32_t percent)
{
	struct press *p = lv_malloc_zeroed(sizeof(*p));

	if (!p)
		return false;
	p->obj = obj;
	p->least = ONE / 100 * percent;
	p->size = p->target = ONE;
	p->scale = LV_SCALE_NONE;
	if (!lv_obj_add_event_cb(obj, event, LV_EVENT_DELETE, p)) {
		lv_free(p);
		return false;
	}
	return lv_obj_add_event_cb(obj, event, LV_EVENT_STATE_CHANGED, p) != NULL;
}
