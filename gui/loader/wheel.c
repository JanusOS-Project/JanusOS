// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The motion of a Picker's options (docs/architecture/input.md). They have one position, in
 * options with a fraction, whoever moves them: the crown takes it along contact by contact
 * (gui/follow.h), a finger directly and by a throw, and at rest it is a whole option. What is
 * selected, told and felt follows from where the options are seen.
 *
 * LVGL's roller moves its options by a finger 1 to 1, by a throw at the lift and by an animation of
 * its own to an option selected. It stays for the options, their look and their layout, and its
 * lift is undone: it has no switch for its motion.
 */
#include "loader/wheel.h"

#include "gui/follow.h"
#include "gui/motion.h"
#include "gui/ticks.h"
#include "osal/time.h"

#include <stdlib.h>

#define ONE GUI_FOLLOW_ONE

/* The contacts of the crown for an option: CONFIG_JANUS_GUI_WHEEL_PHASES where it takes SLOW_MS or
 * more for a detent, and FASTEST where it takes FAST_MS or less, to get through sixty minutes. With
 * six the first detent brings the next option at once, and a second too many does no harm */
#define SLOWEST CONFIG_JANUS_GUI_WHEEL_PHASES
#define FASTEST 3
#define SLOW_MS 110
#define FAST_MS 45
/* The crown rests for so long before the options go to the nearest, in ms */
#define REST_MS 250
/* A wheel has marks that are read, so it follows closer than a grid does */
static const struct gui_follow_pace s_turn = { .share = 200, .least = 180, .most = 500 };
static const struct gui_follow_pace s_settle = { .share = 0, .least = 220, .most = 220 };

/* A finger's px for an option, where the rows are lower than that: more than a fingertip slips */
#define FINGER_PX CONFIG_JANUS_GUI_WHEEL_FINGER_PX
/* How far a finger moves before it moves the options, and to the side before it is no tap */
#define STILL_PX 6
#define STRAY_PX 10
/* A throw slows down evenly to nothing. It goes on for this many ms at the speed it has, for more
 * the faster it is: this many options a second twice as long, and THROW_LONGEST at most */
#define THROW_MS      90
#define THROW_SPEED   20
#define THROW_LONGEST 300
#define THROW_OPTIONS 40
/* Past the first or the last option the others are held back, more and more, up to so many */
#define PAST (ONE * 2 / 3)

struct wheel {
	/* Where the options are and go; on past the last of those that go round */
	struct gui_follow at;
	/* Where the crown or the finger has got to, which past an end is further than they are */
	int32_t want;
	struct gui_follow_pace pace;
	struct gui_motion motion;
	struct gui_ticks ticks;
	/* The options a pulse, 0 for none */
	int32_t every;
	/* The place of the roller's lines with the option selected in the middle, in px */
	int32_t base;
	/* The finger: where it went down, its last place, its speed in 1/256 px a ms, and when it
	 * last moved */
	lv_point_t down, last;
	int32_t speed;
	uint32_t moved;
	/* Which way the crown turned last, 1 or -1 */
	int8_t way;
	bool wraps;
	/* The crown's turn is not over; a finger is on the options, has moved them, or has left
	 * them sideways */
	bool turning, touched, dragged, strayed;
	/* The roller's lines get a new place, nothing else of them changes; its lift is on */
	bool placing, lifting;
};

static void event(lv_event_t *e);

static int32_t floor_div(int32_t a, int32_t b)
{
	return a / b - (a % b < 0);
}

/* The state an object carries for event(), as crown.c finds a tree's */
static struct wheel *wheel_of(lv_obj_t *obj)
{
	uint32_t n = lv_obj_get_event_count(obj);

	for (uint32_t i = 0; i < n; i++) {
		lv_event_dsc_t *d = lv_obj_get_event_dsc(obj, i);

		if (lv_event_dsc_get_cb(d) == event)
			return lv_event_dsc_get_user_data(d);
	}
	return NULL;
}

/* The place of the last option */
static int32_t last_of(lv_obj_t *obj)
{
	return ((int32_t)lv_roller_get_option_count(obj) - 1) * ONE;
}

static int32_t row_of(lv_obj_t *obj)
{
	return lv_font_get_line_height(lv_obj_get_style_text_font(obj, LV_PART_MAIN)) +
	       lv_obj_get_style_text_line_space(obj, LV_PART_MAIN);
}

/* Where something taken past an end is seen */
static int32_t held_back(lv_obj_t *obj, const struct wheel *w, int32_t want)
{
	int32_t past = want < 0 ? want : LV_MAX(0, want - last_of(obj));

	if (w->wraps || !past)
		return want;
	return want - past + past * PAST / (PAST + abs(past));
}

/* The whole option nearest a place, of two as near the one further the way of the turn: the crown
 * turned a little from an option, and left, has still been turned */
static int32_t nearest(lv_obj_t *obj, const struct wheel *w, int32_t place, int way)
{
	int32_t option = way < 0 ? -floor_div(ONE / 2 - place, ONE) :
				   floor_div(place + ONE / 2, ONE);

	return w->wraps ? option : LV_CLAMP(0, option, last_of(obj) / ONE);
}

/* The mark of a place, for its pulse */
static int32_t mark_of(lv_obj_t *obj, const struct wheel *w, int32_t place)
{
	return w->every ? floor_div(nearest(obj, w, place, w->way), w->every) : 0;
}

/* Put the roller's lines where the options are, of which the nearest is selected */
static void place(lv_obj_t *obj, struct wheel *w)
{
	int32_t off = w->at.pos - nearest(obj, w, w->at.pos, w->way) * ONE;

	w->placing = true;
	lv_obj_set_y(lv_obj_get_child(obj, 0),
		     w->base - lv_map(off, -ONE, ONE, -row_of(obj), row_of(obj)));
	w->placing = false;
}

/* Select an option of the roller, which puts its lines there and ends any motion it has begun */
static void select_option(lv_obj_t *obj, struct wheel *w, uint32_t option)
{
	lv_roller_set_selected(obj, option, LV_ANIM_OFF);
	w->base = lv_obj_get_style_y(lv_obj_get_child(obj, 0), LV_PART_MAIN);
}

/* Show the options where they are. The one that has come to the middle is selected and told; false
 * if that was the end of the Picker */
static bool show(lv_obj_t *obj, struct wheel *w)
{
	int32_t count = (int32_t)lv_roller_get_option_count(obj);
	int32_t option = nearest(obj, w, w->at.pos, w->way);

	option -= floor_div(option, count) * count;
	if ((uint32_t)option == lv_roller_get_selected(obj)) {
		place(obj, w);
		return true;
	}
	select_option(obj, w, (uint32_t)option);
	place(obj, w);
	w->lifting = false;
	return lv_obj_send_event(obj, LV_EVENT_VALUE_CHANGED, NULL) == LV_RESULT_OK;
}

/* The options are at rest at an option: the count of those that go round starts over */
static void rest(lv_obj_t *obj, struct wheel *w)
{
	w->turning = false;
	w->want = (int32_t)lv_roller_get_selected(obj) * ONE;
	gui_follow_set(&w->at, w->want);
	/* An end that has been felt stays so until they move */
	w->ticks.mark = mark_of(obj, w, w->want);
}

/* Where they go is where they are, without a motion for it */
static void finish(lv_obj_t *obj, struct wheel *w)
{
	gui_motion_stop(&w->motion);
	gui_follow_set(&w->at, nearest(obj, w, w->turning ? w->want : w->at.target, w->way) * ONE);
	if (show(obj, w))
		rest(obj, w);
}

static void frame(void *owner, int32_t now, bool final)
{
	lv_obj_t *obj = owner;
	struct wheel *w = wheel_of(obj);
	uint32_t still = (uint32_t)now - w->at.contact;
	bool moves;

	(void) final;
	if (w->turning && still > REST_MS) {
		w->turning = false;
		w->pace = s_settle;
		gui_follow_aim(&w->at, nearest(obj, w, w->want, w->way) * ONE, (uint32_t)now);
	}
	moves = gui_follow_step(&w->at, &w->pace, (uint32_t)now);
	if (w->every)
		gui_ticks_pass(&w->ticks,
			       mark_of(obj, w,
				       gui_follow_ahead(&w->at, CONFIG_JANUS_GUI_TICK_LEAD_MS)),
			       osal_time_ms());
	if (!show(obj, w) || moves || w->turning)
		return;
	gui_motion_stop(&w->motion);
	rest(obj, w);
}

static void run(lv_obj_t *obj, struct wheel *w)
{
	if (!w->motion.active && !gui_motion_run(&w->motion, frame, obj))
		finish(obj, w);
}

/* Go to a whole option, as after a finger */
static void go(lv_obj_t *obj, struct wheel *w, int32_t option, struct gui_follow_pace pace)
{
	int32_t last = last_of(obj) / ONE;

	w->turning = false;
	w->pace = pace;
	gui_follow_aim(&w->at, (w->wraps ? option : LV_CLAMP(0, option, last)) * ONE,
		       lv_tick_get());
	run(obj, w);
}

void wheel_turn(lv_obj_t *obj, int phases)
{
	struct wheel *w = wheel_of(obj);
	uint32_t now = lv_tick_get();
	int32_t slow = ONE / SLOWEST, fast = ONE / FASTEST, last = last_of(obj), past;

	/* The finger has them while it is down */
	if (!phases || !last || lv_obj_has_state(obj, LV_STATE_PRESSED))
		return;
	if (!w->turning) {
		w->want = w->at.target;
		w->turning = true;
	}
	phases = LV_CLAMP(-400, phases, 400);
	w->way = phases > 0 ? 1 : -1;
	w->want +=
		phases * (w->at.period ? lv_map(w->at.period, FAST_MS, SLOW_MS, fast, slow) : slow);
	past = w->wraps ? 0 : w->want < 0 ? w->want : LV_MAX(0, w->want - last);
	/* Half an option into an end is felt, as less can come of the contacts alone */
	if (w->every && abs(past) >= ONE / 2)
		gui_ticks_end(&w->ticks, past > 0 ? 1 : -1, osal_time_ms());
	/* No further, so that a turn back is seen at once */
	w->want -= past - LV_CLAMP(-ONE, past, ONE);
	w->pace = s_turn;
	gui_follow_turn(&w->at, held_back(obj, w, w->want), phases, now);
	run(obj, w);
}

/* A finger goes down: the options stay where it finds them */
static void grab(lv_obj_t *obj, struct wheel *w, lv_indev_t *finger)
{
	gui_motion_stop(&w->motion);
	w->turning = w->dragged = w->strayed = w->lifting = false;
	w->touched = true;
	w->want = w->at.pos;
	gui_follow_set(&w->at, w->at.pos);
	gui_ticks_start(&w->ticks, mark_of(obj, w, w->at.pos));
	lv_indev_get_point(finger, &w->down);
	w->last = w->down;
	w->speed = 0;
	w->moved = lv_tick_get();
}

static int32_t finger_px(lv_obj_t *obj)
{
	return LV_MAX(FINGER_PX, row_of(obj));
}

static bool drag(lv_obj_t *obj, struct wheel *w, lv_indev_t *finger)
{
	uint32_t now = lv_tick_get(), ms = LV_MAX(now - w->moved, 1);
	lv_point_t p;
	int32_t dy;

	lv_indev_get_point(finger, &p);
	if (LV_ABS(p.x - w->down.x) > STRAY_PX)
		w->strayed = true;
	if (!w->dragged) {
		if (LV_ABS(p.y - w->down.y) < STILL_PX || !last_of(obj)) {
			place(obj, w);
			return true;
		}
		/* From here on, without the way it took to be sure */
		w->dragged = true;
		w->last = p;
		w->moved = now;
	}
	dy = p.y - w->last.y;
	if (dy) {
		int32_t speed = LV_CLAMP(-4 * 256, dy * 256 / (int32_t)LV_MIN(ms, 96), 4 * 256);

		/* What it was counts for some 24 ms */
		w->speed = ms > 96 ? 0 : (w->speed * 24 + speed * (int32_t)ms) / (24 + (int32_t)ms);
		w->last = p;
		w->moved = now;
		w->want -= dy * ONE / finger_px(obj);
		gui_follow_set(&w->at, held_back(obj, w, w->want));
		if (w->every)
			gui_ticks_pass(&w->ticks, mark_of(obj, w, w->at.pos), osal_time_ms());
	}
	return show(obj, w);
}

/* The finger lifts, or is taken away: a tap brings the option under it to the middle, a throw goes
 * on, and anything else, all that a finger taken away has done, ends at the nearest option. The
 * roller has selected one of its own */
static void lift(lv_obj_t *obj, struct wheel *w, bool lifted)
{
	int32_t count = (int32_t)lv_roller_get_option_count(obj);
	int32_t option = nearest(obj, w, w->at.pos, w->way), away = 0, ms;
	lv_area_t area;

	w->lifting = w->touched = false;
	select_option(obj, w, (uint32_t)(option - floor_div(option, count) * count));
	place(obj, w);
	if (lifted && !w->dragged && !w->strayed) {
		lv_obj_get_coords(obj, &area);
		away = floor_div(w->down.y - (area.y1 + area.y2) / 2 + row_of(obj) / 2,
				 row_of(obj));
	}
	if (away || !lifted || !w->dragged || lv_tick_get() - w->moved > 64 || abs(w->speed) < 16) {
		go(obj, w, option + away, s_settle);
		return;
	}
	/* The speed in 1/65536 of an option a ms, and how long it lasts */
	w->at.speed = -w->speed * 256 / finger_px(obj);
	ms = THROW_MS +
	     (int32_t)((int64_t)abs(w->at.speed) * THROW_MS * 1000 / (THROW_SPEED * 65536LL));
	ms = LV_MIN(ms, THROW_LONGEST);
	away = (int32_t)((int64_t)w->at.speed * ms / (65536 / ONE));
	away = LV_CLAMP(-THROW_OPTIONS * ONE, away, THROW_OPTIONS * ONE);
	w->way = away > 0 ? 1 : -1;
	go(obj, w, floor_div(w->at.pos + away + ONE / 2, ONE),
	   (struct gui_follow_pace){ .least = 6 * ms, .most = 6 * ms });
}

/* Before the roller: what it makes of a lift is not told. A crown's turn that is under way as
 * another target gets the crown ends, before a caption takes the options' place */
static void before(lv_event_t *e)
{
	lv_obj_t *obj = lv_event_get_current_target(e);
	struct wheel *w = lv_event_get_user_data(e);

	switch (lv_event_get_code(e)) {
	case LV_EVENT_RELEASED:
	case LV_EVENT_PRESS_LOST:
		w->lifting = true;
		break;
	case LV_EVENT_VALUE_CHANGED:
		if (w->lifting)
			lv_event_stop_processing(e);
		break;
	case LV_EVENT_STATE_CHANGED:
		if ((lv_event_get_prev_state(e) & LV_STATE_FOCUSED) &&
		    !lv_obj_has_state(obj, LV_STATE_FOCUSED) && w->motion.active)
			finish(obj, w);
		break;
	default:
		break;
	}
}

static void event(lv_event_t *e)
{
	lv_obj_t *obj = lv_event_get_current_target(e);
	struct wheel *w = lv_event_get_user_data(e);

	switch (lv_event_get_code(e)) {
	case LV_EVENT_PRESSED:
		grab(obj, w, lv_event_get_indev(e));
		break;
	case LV_EVENT_PRESSING:
		(void)drag(obj, w, lv_event_get_indev(e));
		break;
	case LV_EVENT_RELEASED:
	case LV_EVENT_PRESS_LOST:
		lift(obj, w, lv_event_get_code(e) == LV_EVENT_RELEASED);
		break;
	case LV_EVENT_INDEV_RESET:
		/* The finger is a page's now, or was let go of already */
		if (w->touched)
			lift(obj, w, false);
		break;
	case LV_EVENT_STYLE_CHANGED:
	case LV_EVENT_SIZE_CHANGED:
		/* The roller has put its lines to the option selected */
		w->base = lv_obj_get_style_y(lv_obj_get_child(obj, 0), LV_PART_MAIN);
		place(obj, w);
		break;
	case LV_EVENT_DELETE:
		gui_motion_stop(&w->motion);
		lv_free(w);
		break;
	default:
		break;
	}
}

/* A place is a style of the lines' label. Told of it, the roller would measure all its options
 * again, at every frame of a motion */
static void placed(lv_event_t *e)
{
	const struct wheel *w = lv_event_get_user_data(e);

	if (w->placing)
		lv_event_stop_processing(e);
}

bool wheel_attach(lv_obj_t *obj, const struct ui_node *node)
{
	const struct ui_field *haptic = ui_field(node, UI_CROWN_HAPTIC);
	const struct ui_field *every = ui_field(node, UI_CROWN_HAPTIC_EVERY);
	const struct ui_field *wrap = ui_field(node, UI_WRAP);
	struct wheel *w = lv_malloc_zeroed(sizeof(*w));

	if (!w)
		return false;
	w->wraps = wrap && wrap->number;
	w->every = haptic && !haptic->number ? 0 : every ? every->number : 1;
	w->way = 1;
	/* The first to be told of the deletion, by which it goes */
	if (!lv_obj_add_event_cb(obj, event, LV_EVENT_ALL, w)) {
		lv_free(w);
		return false;
	}
	return lv_obj_add_event_cb(obj, before, LV_EVENT_ALL | LV_EVENT_PREPROCESS, w) &&
	       lv_obj_add_event_cb(lv_obj_get_child(obj, 0), placed,
				   LV_EVENT_STYLE_CHANGED | LV_EVENT_PREPROCESS, w);
}

void wheel_show(lv_obj_t *obj, uint32_t option)
{
	struct wheel *w = wheel_of(obj);

	gui_motion_stop(&w->motion);
	select_option(obj, w, option);
	rest(obj, w);
	gui_ticks_start(&w->ticks, w->ticks.mark);
}

bool wheel_dragged(lv_obj_t *obj)
{
	const struct wheel *w = wheel_of(obj);

	return w && w->dragged;
}

bool wheel_moving(lv_obj_t *obj)
{
	const struct wheel *w = wheel_of(obj);

	return w->motion.active || (w->dragged && lv_obj_has_state(obj, LV_STATE_PRESSED));
}
