// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The value of a Slider (loader/slider.h). It has one place on the bar, whoever moves it: a finger
 * takes it along px by px, the crown contact by contact through a position that follows it
 * (gui/follow.h), and what the subject says in the motion of a Gauge. What is told and felt is
 * where the bar is seen, as with the options of a Picker (wheel.c).
 *
 * For a second after a finger or the crown has moved it what the subject says is only noted: it
 * may be the answer to a value set some time ago.
 *
 * A place is a part of the whole (loader/shape.h). gui/follow.h takes it for 1/256 of its unit,
 * which is then about a px of the screen.
 */
#include "loader/slider.h"

#include "core/core.h"
#include "datacenter/datacenter.h"
#include "datacenter/topics/system.h"
#include "gui/follow.h"
#include "gui/gui.h"
#include "gui/motion.h"
#include "gui/target.h"
#include "gui/ticks.h"
#include "loader/gauge.h"
#include "loader/shape.h"
#include "osal/time.h"

#include <stdlib.h>

/* Contacts in a detent */
#define DETENT 4
/* The highest value an event has room for */
#define MOST 32767
/* How far a finger goes before it moves the value */
#define STILL_PX 6
/* The crown rests for so long before the value goes to a whole step, in ms */
#define REST_MS 250
/* To a whole value, and to what the subject says */
#define SETTLE_MS 180
#define MOVE_MS	  300
/* What the subject says waits so long after the last movement */
#define HOLD_MS 1000
/* One value is told no sooner after another */
#define TELL_MS 50

/* As close as a list, whose content is read as it moves */
static const struct gui_follow_pace s_turn = { .share = 190, .least = 160, .most = 570 };

struct slider {
	struct shape shape;
	/* Where the value is seen, and goes */
	struct gui_follow at;
	struct gui_motion motion;
	struct gui_ticks ticks;
	struct gauge_ends ends;
	/* What a detent moves it by, and the detents to a pulse, 0 for none */
	int32_t step, every;
	/* The value it shows, the last one it told, and the subject's */
	int32_t value, told, bound;
	/* The turn: its steps are counted from a value, and its contacts from there; which way it
	 * goes; the end it has got to, -1 or 1, or 0, and its contacts that push on into that */
	int32_t base, turned, into;
	int8_t way, end;
	bool turning;
	/* The finger: where it went down, and was last along the bar; from where on the screen,
	 * and from which place, it moves the value, once that is known; whether it is on the
	 * Slider, moves the value, or has something else to scroll */
	lv_point_t down;
	int32_t last, start, from;
	bool anchored;
	bool touched, dragged, strayed;
	bool animated, building;
	/* One shot each, while there is something to wait for: the subject's value, and the time to
	 * tell the next one */
	lv_timer_t *hold, *tell;
	uint32_t told_at;
};

/* The one a finger or the crown moved last, which the screen going off ends the movement of */
static struct slider *s_used;

static void event(lv_event_t *e);
static void follow_bound(struct slider *s);

static struct slider *slider_of(lv_obj_t *obj)
{
	uint32_t n = lv_obj_get_event_count(obj);

	for (uint32_t i = 0; i < n; i++) {
		lv_event_dsc_t *d = lv_obj_get_event_dsc(obj, i);

		if (lv_event_dsc_get_cb(d) == event)
			return lv_event_dsc_get_user_data(d);
	}
	return NULL;
}

bool slider_value(lv_obj_t *obj, int32_t *value)
{
	const struct slider *s = slider_of(obj);

	if (s)
		*value = s->value;
	return s != NULL;
}

/* ------------------------------------------------------------------ values and places */

/* 0 for one that has nothing to set: its maximum is not above its minimum */
static int32_t span(const struct slider *s)
{
	return LV_MAX(s->ends.max - s->ends.min, 0);
}

static int32_t within(const struct slider *s, int32_t value)
{
	return LV_MAX(s->ends.min, LV_MIN(value, s->ends.max));
}

static int32_t place_of(const struct slider *s, int32_t value)
{
	return shape_part(value, s->ends.min, s->ends.max);
}

static int64_t floor_div(int64_t a, int64_t b)
{
	return a / b - (a % b < 0);
}

/* The whole step nearest to a way from the turn's base, in 1/65536 of a value; of two as near the
 * one farther the way of the turn */
static int32_t stepped(const struct slider *s, int64_t away)
{
	int64_t step = (int64_t)s->step * SHAPE_WHOLE;
	int64_t n = s->way < 0 ? -floor_div(step / 2 - away, step) :
				 floor_div(away + step / 2, step);

	return within(s, (int32_t)LV_CLAMP(INT32_MIN, s->base + n * s->step, INT32_MAX));
}

/* The value a place is at: with the crown the nearest whole step of the turn, and any with a
 * finger */
static int32_t value_at(const struct slider *s, int32_t place)
{
	int64_t from;

	if (place <= 0)
		return s->ends.min;
	if (place >= SHAPE_WHOLE)
		return s->ends.max;
	from = (int64_t)place * span(s);
	if (s->touched)
		return within(s, s->ends.min + (int32_t)((from + SHAPE_WHOLE / 2) / SHAPE_WHOLE));
	return stepped(s, from - (int64_t)(s->base - s->ends.min) * SHAPE_WHOLE);
}

/* Values pass a mark at each whole number of pulses' steps from the minimum: every step passes one,
 * wherever it begins */
static int32_t mark_of(const struct slider *s, int32_t value)
{
	return s->every ? (int32_t)((value - s->ends.min) / ((int64_t)s->step * s->every)) : 0;
}

/* ------------------------------------------------------------------ what is told */

/* Tell the value it shows now, if that is not known. Whoever hears of it may delete the object: it
 * is the last thing a caller does */
static void tell_now(struct slider *s)
{
	if (s->tell) {
		lv_timer_delete(s->tell);
		s->tell = NULL;
	}
	if (s->value == s->told)
		return;
	s->told = s->value;
	s->told_at = lv_tick_get();
	lv_obj_send_event(s->shape.obj, LV_EVENT_VALUE_CHANGED, NULL);
}

static void tell_due(lv_timer_t *timer)
{
	tell_now(lv_timer_get_user_data(timer));
}

/* The value has changed: tell it once the last one is old enough */
static void tell(struct slider *s)
{
	uint32_t since = lv_tick_get() - s->told_at;

	if (s->tell)
		return;
	if (since < TELL_MS)
		s->tell = lv_timer_create(tell_due, TELL_MS - since, s);
	if (!s->tell)
		tell_now(s);
}

/* Show the place where it is, and tell of its value. The last thing a caller does */
static void show(struct slider *s)
{
	int32_t value = value_at(s, s->at.pos);

	shape_show(&s->shape, s->at.pos, s->at.target);
	if (value == s->value)
		return;
	s->value = value;
	tell(s);
}

/* ------------------------------------------------------------------ who moves it */

/* No finger and no turn has moved it for a while: the subject's value shows again */
static void held(lv_timer_t *timer)
{
	struct slider *s = lv_timer_get_user_data(timer);

	lv_timer_delete(timer);
	s->hold = NULL;
	follow_bound(s);
}

/* The user moves it. Without memory for the timer the subject's next value shows at once */
static void use(struct slider *s)
{
	s_used = s;
	if (s->hold)
		lv_timer_reset(s->hold);
	else
		s->hold = lv_timer_create(held, HOLD_MS, s);
}

/* The way to a value that is not the user's to set: it is the value from the start */
static void slide(void *owner, int32_t place, bool final)
{
	struct slider *s = owner;

	if (!final && !lv_obj_is_visible(s->shape.obj)) {
		gui_motion_finish(&s->motion);
		return;
	}
	gui_follow_set(&s->at, place);
	shape_show(&s->shape, place, s->motion.target);
}

static void slide_to(struct slider *s, int32_t value, uint32_t ms)
{
	s->turning = false;
	if (s->building || gui_dark() || !lv_obj_is_visible(s->shape.obj))
		ms = 0;
	gui_motion_set(&s->motion, s->at.pos, 0);
	/* A finger that is on it goes on from there */
	s->anchored = false;
	gui_motion_to(&s->motion, place_of(s, value), ms, slide, s);
}

static void follow_bound(struct slider *s)
{
	/* What it shows from here on nobody has set: there is nothing to tell */
	s->value = s->told = within(s, s->bound);
	if (s->tell) {
		lv_timer_delete(s->tell);
		s->tell = NULL;
	}
	slide_to(s, s->value, s->animated ? MOVE_MS : 0);
}

static void value_changed(lv_observer_t *observer, lv_subject_t *subject)
{
	struct slider *s = lv_observer_get_user_data(observer);

	s->bound = lv_subject_get_int(subject);
	if (!s->building && !s->hold)
		follow_bound(s);
}

/* The value stays, as far as the new end allows it, and nothing is told: whoever has the maximum
 * knows it */
static void most_changed(lv_observer_t *observer, lv_subject_t *subject)
{
	struct slider *s = lv_observer_get_user_data(observer);

	s->ends.max = LV_CLAMP(s->ends.min, lv_subject_get_int(subject), MOST);
	if (s->building)
		return;
	if (!s->hold) {
		follow_bound(s);
		return;
	}
	if (s->value == s->told)
		s->told = within(s, s->value);
	s->value = within(s, s->value);
	slide_to(s, s->value, 0);
}

/* ------------------------------------------------------------------ the crown */

/* The value of the end the turn is at */
static int32_t end_of(const struct slider *s)
{
	return s->end > 0 ? s->ends.max : s->ends.min;
}

/* Where the turn has got to, in contacts from its base, is a whole step from here on */
static void turn_over(struct slider *s, uint32_t now)
{
	int64_t away = (int64_t)s->turned * s->step * (SHAPE_WHOLE / DETENT);

	s->turning = false;
	gui_follow_aim(&s->at, place_of(s, stepped(s, away)), now);
}

/* What is felt belongs to what is seen: a mark for each step, and an end the turn goes on into for
 * half a detent, as less can come of the contacts alone. The last step before such an end is that
 * end alone, once the motor can tell it from the step before */
static void feel(struct slider *s)
{
	int32_t ahead = gui_follow_ahead(&s->at, CONFIG_JANUS_GUI_TICK_LEAD_MS);
	int32_t mark = mark_of(s, value_at(s, ahead));
	bool into = s->end && s->into >= DETENT / 2;
	uint32_t now = osal_time_ms();

	if (into && ahead == place_of(s, end_of(s))) {
		s->ticks.mark = mark;
		if (!s->ticks.felt || now - s->ticks.pulsed >= CONFIG_JANUS_GUI_TICK_GAP_MS)
			gui_ticks_end(&s->ticks, s->end, now);
	} else if (into && mark == mark_of(s, end_of(s))) {
		s->ticks.mark = mark;
	} else {
		gui_ticks_pass(&s->ticks, mark, now);
	}
}

static void frame(void *owner, int32_t now, bool final)
{
	struct slider *s = owner;
	bool moves;

	(void) final;
	if (s->turning && (uint32_t)now - s->at.contact > REST_MS)
		turn_over(s, (uint32_t)now);
	moves = gui_follow_step(&s->at, &s_turn, (uint32_t)now);
	if (s->every)
		feel(s);
	if (!moves && !s->turning)
		gui_motion_stop(&s->motion);
	show(s);
}

/* Where it goes is where it is, without frames for the way, and all is told */
static void finish(struct slider *s)
{
	if (s->turning || s->at.running) {
		if (s->turning)
			turn_over(s, lv_tick_get());
		gui_motion_stop(&s->motion);
		gui_follow_set(&s->at, s->at.target);
		s->value = value_at(s, s->at.pos);
		shape_show(&s->shape, s->at.pos, s->at.target);
	} else {
		gui_motion_finish(&s->motion);
	}
	tell_now(s);
}

/* The turn is at an end, and so many of its last contacts are beyond it. Those of the detent that
 * has got there push on nothing yet: what is felt of them is the detent */
static void ends(struct slider *s, int32_t beyond, int8_t end)
{
	int32_t all = abs(s->turned), here = LV_MAX(all - beyond, 0);

	s->end = end;
	s->into = here ? all - (here + DETENT - 1) / DETENT * DETENT : beyond;
}

/* Where the contacts take it, in quarters of a value from the minimum */
static int64_t contacts(struct slider *s, int phases)
{
	int64_t all = (int64_t)span(s) * DETENT, want;

	if (s->end && s->end == s->way) {
		s->into += abs(phases);
		return s->end > 0 ? all : 0;
	}
	/* From an end it goes back with the first contact, by whole steps from there. On the way to
	 * it the steps are those from where the turn began */
	if (s->end) {
		s->base = end_of(s);
		s->turned = 0;
		s->end = 0;
	}
	s->turned += phases;
	want = (int64_t)(s->base - s->ends.min) * DETENT + (int64_t)s->step * s->turned;
	if (want > all)
		ends(s, (int32_t)((want - all + s->step - 1) / s->step), 1);
	else if (want < 0)
		ends(s, (int32_t)((-want + s->step - 1) / s->step), -1);
	return LV_CLAMP(0, want, all);
}

void slider_turn(lv_obj_t *obj, int phases)
{
	struct slider *s = slider_of(obj);
	uint32_t now = lv_tick_get();
	int64_t want;

	/* The finger has it while it is down */
	if (!s || !phases || s->touched || !span(s))
		return;
	if (!s->turning) {
		/* An end that has been felt stays so until the value leaves it */
		int32_t mark = mark_of(s, s->value);

		if (s->value == (s->ticks.end > 0 ? s->ends.max : s->ends.min))
			s->ticks.mark = mark;
		else
			gui_ticks_start(&s->ticks, mark);
		/* On its way to what the subject says it is there at once: nobody has set or
		 * felt what lies between */
		if (!s->at.running)
			gui_motion_finish(&s->motion);
		gui_motion_stop(&s->motion);
		s->base = s->value;
		s->turned = s->into = 0;
		s->end = 0;
		s->turning = true;
	}
	phases = LV_CLAMP(-400, phases, 400);
	s->way = phases > 0 ? 1 : -1;
	want = contacts(s, phases);
	gui_follow_turn(&s->at, (int32_t)(want * SHAPE_WHOLE / ((int64_t)span(s) * DETENT)), phases,
			now);
	use(s);
	if (!s->motion.active && !gui_motion_run(&s->motion, frame, s))
		finish(s);
}

/* ------------------------------------------------------------------ the finger */

/* Where a point is along the bar, on the screen */
static int32_t along(const struct slider *s, lv_point_t p)
{
	return s->shape.up ? -p.y : p.x;
}

/* A list around it scrolls by a finger that does not move the value, and by no other */
static void hold_list(struct slider *s, bool still)
{
	lv_obj_set_scroll_chain_hor(s->shape.obj, !still);
	lv_obj_set_scroll_chain_ver(s->shape.obj, !still);
}

/* A finger goes down: the value stays where it finds it */
static void grab(struct slider *s, lv_indev_t *finger)
{
	if (s->turning || s->at.running) {
		s->turning = false;
		gui_motion_stop(&s->motion);
		gui_follow_set(&s->at, s->at.pos);
	}
	s->touched = true;
	s->dragged = s->strayed = false;
	lv_indev_get_point(finger, &s->down);
	s->last = along(s, s->down);
}

static void drag(struct slider *s, lv_indev_t *finger)
{
	int32_t at, place;
	lv_point_t p;

	if (lv_indev_get_scroll_obj(finger))
		s->strayed = true;
	if (!s->touched || s->strayed || !span(s))
		return;
	lv_indev_get_point(finger, &p);
	at = along(s, p);
	/* LVGL tells of a finger that lies still, too */
	if (at == s->last)
		return;
	s->last = at;
	if (!s->dragged) {
		if (abs(at - along(s, s->down)) < STILL_PX)
			return;
		s->dragged = true;
		s->anchored = false;
		hold_list(s, true);
	}
	if (!s->anchored) {
		/* From here on, without the way it took to be sure, and from where it comes to
		 * rest if it is on its way */
		s->anchored = true;
		s->start = at;
		s->from = s->motion.active ? s->motion.target : s->at.pos;
		return;
	}
	place = s->from +
		(int32_t)((int64_t)(at - s->start) * SHAPE_WHOLE / shape_length(&s->shape));
	if (place < 0 || place > SHAPE_WHOLE) {
		/* No further, so that a turn back is seen at once */
		place = LV_CLAMP(0, place, SHAPE_WHOLE);
		s->start = at;
		s->from = place;
	}
	if (place == s->at.pos)
		return;
	gui_motion_stop(&s->motion);
	gui_follow_set(&s->at, place);
	use(s);
	show(s);
}

/* It lifts, or is taken away, and the value stays: at a whole one */
static void lift(struct slider *s)
{
	bool dragged = s->dragged;

	s->touched = s->dragged = false;
	if (dragged)
		hold_list(s, false);
	if (s->at.pos != place_of(s, s->value) && !s->motion.active)
		slide_to(s, s->value, SETTLE_MS);
	tell_now(s);
}

/* ------------------------------------------------------------------ the object */

/* The screen goes off, and with it the frames and the timers: what has been set is told now */
static void screen_changed(const struct dc_topic *topic, const void *payload, void *user)
{
	const struct dc_system_screen *screen = payload;

	(void)topic;
	(void)user;
	if (s_used && screen->state != DC_SCREEN_ON)
		finish(s_used);
}

/* Follow the screen, once, from the first Slider on */
static void follow_screen(void)
{
	static bool following;
	dc_exec_t exec = gui_dc_exec();

	if (!following && exec)
		following = dc_subscribe(&dc_system_screen, exec, screen_changed, NULL) != NULL;
}

static void event(lv_event_t *e)
{
	struct slider *s = lv_event_get_user_data(e);

	switch (lv_event_get_code(e)) {
	case LV_EVENT_DRAW_MAIN:
		shape_draw(&s->shape, lv_event_get_layer(e));
		break;
	case LV_EVENT_PRESSED:
		grab(s, lv_event_get_indev(e));
		break;
	case LV_EVENT_PRESSING:
		drag(s, lv_event_get_indev(e));
		break;
	case LV_EVENT_RELEASED:
	case LV_EVENT_PRESS_LOST:
	case LV_EVENT_INDEV_RESET:
		if (s->touched)
			lift(s);
		break;
	case LV_EVENT_DELETE:
		gui_motion_stop(&s->motion);
		if (s->hold)
			lv_timer_delete(s->hold);
		if (s_used == s)
			s_used = NULL;
		/* Before those that listen go, too */
		tell_now(s);
		lv_free(s);
		break;
	default:
		break;
	}
}

lv_obj_t *slider_create(lv_obj_t *parent)
{
	lv_obj_t *obj = lv_obj_create(parent);

	if (obj)
		shape_reset(obj);
	return obj;
}

bool slider_attach(const struct page_plan *plan, const struct ui_node *node, lv_obj_t *obj)
{
	const struct ui_field *step = ui_field(node, UI_STEP);
	const struct ui_field *crown = ui_field(node, UI_CROWN);
	const struct ui_field *haptic = ui_field(node, UI_CROWN_HAPTIC);
	const struct ui_field *every = ui_field(node, UI_CROWN_HAPTIC_EVERY);
	const struct ui_field *animated = ui_field(node, UI_ANIMATED);
	lv_subject_t *subject = plan_bound(plan, node, UI_BIND, PLAN_NUMBER);
	struct gauge_ends ends;
	struct slider *s;

	if (!subject || !gauge_ends(plan, node, &ends))
		return false;
	s = lv_malloc_zeroed(sizeof(*s));
	if (!s)
		return false;
	shape_init(&s->shape, obj, node);
	s->ends = ends;
	s->step = step ? step->number : 1;
	s->every = every ? every->number : 1;
	if (!crown || !crown->number || (haptic && !haptic->number))
		s->every = 0;
	s->way = 1;
	s->animated = !animated || animated->number;
	s->told_at = lv_tick_get() - TELL_MS;
	s->building = true;
	/* The first to be told of the deletion, by which it goes */
	if (!lv_obj_add_event_cb(obj, event, LV_EVENT_ALL, s)) {
		lv_free(s);
		return false;
	}
	follow_screen();
	gui_target_follows(obj, s->shape.up ? LV_DIR_VER : LV_DIR_HOR);
	if ((ends.most && !lv_subject_add_observer_obj(ends.most, most_changed, obj, s)) ||
	    !lv_subject_add_observer_obj(subject, value_changed, obj, s))
		return false;
	follow_bound(s);
	s->building = false;
	return true;
}
