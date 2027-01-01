// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The crown targets of a tree the loader builds: which one the crown turns, choosing it by
 * touch, and which attributes say how it is turned. What moves, and is felt, is up to the
 * scroller of a Scroll (scroller.c), the wheel of a Picker (wheel.c) and the Slider (slider.c).
 */
#include "gui/crown.h"
#include "loader/crown.h"
#include "loader/scroller.h"
#include "loader/slider.h"
#include "loader/wheel.h"

/* The step of a Scroll that names none, in px per detent */
#define DEFAULT_STEP 56

/* One target of a tree: a Scroll, a Picker or a Slider, and what turns it by so many contacts */
struct crown_target {
	lv_obj_t *obj;
	void (*turn)(lv_obj_t *obj, int phases);
	bool is_default;
};

/*
 * The crown targets of one tree, from its first one until the tree goes. The root owns the
 * state: its LV_EVENT_DELETE, which comes before any child is deleted, removes the targets'
 * callbacks, the things that hold the state, then frees it. Nothing else frees it: a cancelled
 * build deletes the root it made, and so does a tree that goes away.
 */
struct crown_state {
	struct crown_target targets[UI_CROWN_TARGETS];
	uint8_t count;
	uint8_t active; /* index in targets: the one in use, which has the focused state */
};

static void target_event(lv_event_t *e);
static void root_deleted(lv_event_t *e);

static unsigned index_of(const struct crown_state *s, const lv_obj_t *obj)
{
	for (unsigned i = 0; i < s->count; i++)
		if (s->targets[i].obj == obj)
			return i;
	return s->active;
}

/* Make the target at index the one in use: the focused state, which only this file gives
 * and takes, moves with it. LV_STATE_FOCUSED is set on the state directly: an
 * LV_EVENT_FOCUSED would also run the widgets' own handlers for a keyboard or encoder focus,
 * which a crown target is not. */
static void choose(struct crown_state *s, unsigned index)
{
	if (index == s->active)
		return;
	lv_obj_remove_state(s->targets[s->active].obj, LV_STATE_FOCUSED);
	lv_obj_add_state(s->targets[index].obj, LV_STATE_FOCUSED);
	s->active = index;
}

/* A press on a target, or a finger scrolling it, makes it the one in use. A press on a
 * child that takes clicks itself never reaches here: LVGL sends that child the event. */
static void target_event(lv_event_t *e)
{
	struct crown_state *s = lv_event_get_user_data(e);
	unsigned index = index_of(s, lv_event_get_current_target(e));
	lv_indev_t *indev;

	if (lv_event_get_code(e) == LV_EVENT_PRESSED) {
		choose(s, index);
		return;
	}
	/* LV_EVENT_SCROLL_BEGIN. Every scroll sends it, a programmatic one with LV_ANIM_OFF
	 * included: LVGL's layout and scroll_to_view, an app, or the motion of a turn. The
	 * event does not say whose scroll it is; the input device does. A finger's is one LVGL's
	 * pointer makes: it finds the object to scroll and makes that the device's scroll object
	 * before it sends this event, and keeps it so while the finger drags and throws. So the
	 * scroll is a finger's only while the device in use has this target as its scroll
	 * object. */
	indev = lv_indev_active();
	if (indev && lv_indev_get_scroll_obj(indev) == s->targets[index].obj)
		choose(s, index);
}

/* The root goes: the state goes with it, after nothing can reach it. Children are deleted
 * after this, and their events with them, but a target's callbacks hold the state until
 * removed. */
static void root_deleted(lv_event_t *e)
{
	struct crown_state *s = lv_event_get_user_data(e);

	for (unsigned i = 0; i < s->count; i++)
		lv_obj_remove_event_cb(s->targets[i].obj, target_event);
	lv_free(s);
}

/* The crown state of a tree, which its root carries: found by the callback that frees it,
 * as widgets.c finds a widget's definition. The root's user data is left to its users. */
static struct crown_state *state_of(lv_obj_t *root)
{
	uint32_t n = root ? lv_obj_get_event_count(root) : 0;

	for (uint32_t i = 0; i < n; i++) {
		lv_event_dsc_t *d = lv_obj_get_event_dsc(root, i);

		if (lv_event_dsc_get_cb(d) == root_deleted)
			return lv_event_dsc_get_user_data(d);
	}
	return NULL;
}

/* The target a turn would move now, as far as the tree shows: the one in use while it is
 * shown; else the default, if that is shown; else none. Only which one is said: the default
 * does not become the one in use here, as a query, gui_crown_active(), must change nothing.
 * A turn makes the change. lv_obj_is_visible() says so for an object and every ancestor of
 * it, by the coords of a layout, which is that of the whole screen: the first turn may come
 * before the first frame has laid the tree out, so that is done first. */
static struct crown_target *shown(struct crown_state *s)
{
	struct crown_target *t = &s->targets[s->active];

	lv_obj_update_layout(t->obj);
	if (lv_obj_is_visible(t->obj))
		return t;
	for (unsigned i = 0; i < s->count; i++) {
		struct crown_target *d = &s->targets[i];

		if (d->is_default && d != t && lv_obj_is_visible(d->obj))
			return d;
	}
	return NULL;
}

bool crown_declared(const struct ui_node *node)
{
	const struct ui_field *f = ui_field(node, UI_CROWN);

	return f && f->number;
}

/* How the crown moves a Scroll. A pulse a detent by default; crownHaptic="none" turns it off, and
 * the reader keeps crownHapticEvery from a "none" */
static struct scroller_turns turns_of(const struct ui_node *node)
{
	const struct ui_field *step = ui_field(node, UI_CROWN_STEP);
	const struct ui_field *snap = ui_field(node, UI_CROWN_SNAP);
	const struct ui_field *haptic = ui_field(node, UI_CROWN_HAPTIC);
	const struct ui_field *every = ui_field(node, UI_CROWN_HAPTIC_EVERY);
	struct scroller_turns turns = {
		.step = step ? step->number : DEFAULT_STEP,
		.every = every ? every->number : 1,
		.snap = snap && snap->number,
	};

	if (haptic && !haptic->number)
		turns.every = 0;
	return turns;
}

bool crown_register(struct crown_state **state, const struct ui_node *node, lv_obj_t *obj,
		    lv_obj_t *root)
{
	const struct ui_field *is_default = ui_field(node, UI_CROWN_DEFAULT);
	struct scroller_turns turns = turns_of(node);
	struct crown_state *s = *state;
	struct crown_target *t;
	lv_event_dsc_t *d;

	if (!s) {
		s = lv_malloc_zeroed(sizeof(*s));
		if (!s)
			return false;
		/* From here the root owns the state, whatever comes of this build */
		if (!lv_obj_add_event_cb(root, root_deleted, LV_EVENT_DELETE, s)) {
			lv_free(s);
			return false;
		}
		*state = s;
	}
	t = &s->targets[s->count];
	t->obj = obj;
	t->turn = node->kind == UI_PICKER ? wheel_turn :
		  node->kind == UI_SLIDER ? slider_turn :
					    scroller_turn;
	t->is_default = is_default && is_default->number;
	if (node->kind == UI_SCROLL)
		scroller_set_turns(obj, &turns);
	d = lv_obj_add_event_cb(obj, target_event, LV_EVENT_PRESSED, s);
	if (d)
		d = lv_obj_add_event_cb(obj, target_event, LV_EVENT_SCROLL_BEGIN, s);
	if (!d) {
		lv_obj_remove_event_cb(obj, target_event);
		if (!s->count) {
			*state = NULL;
			lv_obj_remove_event_cb(root, root_deleted);
			lv_free(s);
		}
		return false;
	}
	s->count++;
	return true;
}

void crown_finish(struct crown_state *s)
{
	unsigned default_index = 0;

	if (!s)
		return;
	/* The reader makes sure there is exactly one default of several targets; of one, it is
	 * the default whether or not it says so */
	for (unsigned i = 0; i < s->count; i++)
		if (s->targets[i].is_default)
			default_index = i;
	s->active = default_index;
	lv_obj_add_state(s->targets[default_index].obj, LV_STATE_FOCUSED);
}

lv_obj_t *gui_crown_active(lv_obj_t *page)
{
	struct crown_state *s = state_of(page);
	struct crown_target *t = s ? shown(s) : NULL;

	return t ? t->obj : NULL;
}

bool gui_crown_turn(lv_obj_t *page, int steps, int phases)
{
	struct crown_state *s = state_of(page);
	struct crown_target *t = s ? shown(s) : NULL;

	(void)steps;
	if (!t)
		return false;
	/* A default shown in place of the one in use, which is hidden, becomes the one in use:
	 * the turn is what makes the change, which the query leaves to it */
	choose(s, (unsigned)(t - s->targets));
	/* All go by the contacts, and are felt as what they move passes */
	t->turn(t->obj, phases);
	return true;
}
