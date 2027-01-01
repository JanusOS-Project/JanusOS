// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Gestures: the pointer input device's read callback is wrapped, so that each sample is seen here
 * before LVGL processes it. A hold is found in the same samples: LVGL reads the device on its
 * timer whether the finger moved or not, so one comes soon after the time is up. What a finger that
 * has moved does not do any more, tap, is kept back where LVGL tells the device of it.
 *
 * A finger that has moved a few px moves the page on trial, while the press is still LVGL's. And
 * one that goes down at an edge from which it may drag is kept from LVGL until it is known what it
 * does: LVGL then gets the press late, with what the finger has done since right after it. One that
 * lets go so near that it still taps, although a page or a list has begun to follow it, taps after
 * all: LVGL gets a press and a release of their own there. And where a press falls beside what
 * takes one, LVGL is told that it is there (target.c). The points here are the panel's all the
 * same.
 *
 * What a finger drags is under it. What is not as the finger begins, as it came later or has an
 * edge elsewhere that the finger draws it by, catches up with it within
 * CONFIG_JANUS_GESTURE_CATCH_MS: how far it is behind goes to nothing by the clock, frame by frame,
 * also while the finger rests. Where it goes as the finger lets go is the finger's to say all the
 * same, by its own way and speed.
 */
#include "gui/gesture.h"
#include "compositor/still.h"
#include "gesture/record.h"
#include "gesture/target.h"
#include "gui/motion.h"
#include "gui/scroll.h"
#include "gui/transition.h"
#include "osal/log.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

LOG_MODULE_DECLARE(gui, CONFIG_JANUS_GUI_LOG_LEVEL);

#ifdef CONFIG_JANUS_GESTURE_LOG
#define GESTURE_LOG 1
#else
#define GESTURE_LOG 0
#endif

static gesture_begin_cb s_begin;
static void (*hint)(bool);
static bool hinted;
void gesture_hold_hint(void (*callback)(bool))
{
	hint = callback;
}

static void predict_hold(bool on)
{
	if (hint && on != hinted) {
		hinted = on;
		hint(on);
	}
}
static lv_indev_t *s_indev;
static lv_indev_read_cb_t s_read;
static struct tr_run *released;
static uint32_t release_id;

void gesture_finish_on_press(struct tr_run *run)
{
	released = run;
	release_id = tr_serial(run);
}

/* A page may enter between pointer-down and crossing the drag or
 * hold threshold. Resolve it before looking up the receiver's layer. */
static void settle_pending(void)
{
	struct tr_run *run = released;
	uint32_t id = release_id;

	release_id = 0;
	if (id && tr_serial(run) == id)
		tr_settle(run);
}

/* The last points of a press, as many as a finger makes in FLICK_MS with one every 5 ms */
#define POINTS 24
/* The time a drag must have kept its speed for to be a flick, and the time its speed is taken over
 * as it is let go. A finger that lies on the glass moves by a few px as it rolls on and off */
#define FLICK_MS 100
#define SPEED_MS 48
/* No finger stays on the glass for longer than this for one thing: what does is something else that
 * lies there, and moves with the arm */
#define LONGEST_MS 60000
/* How long a drag that was let go of waits for its transition: later it would come unexpected */
#define KEPT_MS 500

_Static_assert(CONFIG_JANUS_GESTURE_TAP_PX >= CONFIG_JANUS_GESTURE_SLOP_PX,
	       "a finger that has not begun to drag taps");

/* The press being read */
static struct {
	bool down;
	/* It moved far enough to be a drag, and the receiver was asked; or it took a hold */
	bool decided;
	/* The receiver was asked before that already, for something to move on trial */
	bool tried;
	/* The receiver has it, as a drag or a hold: LVGL is to do nothing with it */
	bool ours;
	/* LVGL has not been told of it: it began at an edge */
	bool kept;
	/* The receiver may take a drag from that edge, and is told once none can come any more */
	bool near;
	/* It takes one that way from there that goes aside as well (GESTURE_SLANTED) */
	bool leans;
	enum gesture_dir lean;
	/* The receiver was asked about a hold, and did not take it */
	bool held;
	/* It has been as far from where it pressed as a drag goes: it is no hold any more */
	bool far;
	/* And farther than a finger that taps: it taps nothing any more */
	bool away;
	/* It became a drag, whoever has it. One that is the receiver's otherwise is a hold */
	bool drag;
	/* It is from before the screen was lit: nothing it does until it lifts is for anybody */
	bool stray;
	/* When and where the finger last did something: went down, or moved a drag further */
	uint32_t used;
	lv_point_t rest;
	/* When it pressed */
	uint32_t t0;
	struct gesture g;
	/* The receiver's transition, while the drag is the gesture's */
	struct tr_run *run;
	uint32_t serial;
	lv_point_t at;
	/* The press is the gesture's, without a transition yet: the receiver is asked again */
	bool later;
	/* The finger let go meanwhile, to go all the way: when, and how fast, in px/s */
	uint32_t let_go;
	int32_t v;
	/* Along the drag's direction, in px: how far it got, and how much farther what it moves has
	 * to go to be under it */
	int32_t dist;
	int32_t more;
	/* The points made up to now, n in all, the last POINTS of them kept in a ring */
	struct {
		uint32_t t;
		lv_point_t at;
	} points[POINTS];
	unsigned int n;
} s_press;

/* How far what the finger drags is behind it, in px, on its way to 0 */
static struct gui_motion s_behind;

/* The screen is lit, and since when */
static bool s_lit = true;
static uint32_t s_lit_at;

/* What LVGL has pressed, until it lets go of it */
static lv_obj_t *s_widget;
/* The point read last, while LVGL first gets the press that was kept from it */
static lv_indev_data_t s_next;
static bool s_waits;
/* A tap LVGL is still to be told of: its press and its release, or the release alone; the widget
 * the finger pressed, and where on it; and whether more points of the finger's follow. Until the
 * next one LVGL throws nothing it has scrolled */
static struct {
	enum {
		TAP_NONE,
		TAP_RELEASE,
		TAP_PRESS
	} left;
	lv_obj_t *obj;
	lv_point_t in;
	uint32_t t;
	bool more, still;
} s_tap;
/* LVGL has a press, whose points are this far from the panel's */
static bool s_told;
static lv_point_t s_shift;

/* How far a point is from the press that way, in px; negative if it is the other way */
static int32_t toward(enum gesture_dir dir, lv_point_t at)
{
	int32_t dx = at.x - s_press.g.start.x;
	int32_t dy = at.y - s_press.g.start.y;

	switch (dir) {
	case GESTURE_LEFT:
		return -dx;
	case GESTURE_RIGHT:
		return dx;
	case GESTURE_UP:
		return -dy;
	default:
		return dy;
	}
}

/* How far a point is along the drag's direction; negative if back past its start */
static int32_t along(lv_point_t at)
{
	return toward(s_press.g.dir, at);
}

/* The way a drag goes, all of it: the screen's width or height */
static int32_t full(lv_indev_t *indev)
{
	lv_display_t *disp = lv_indev_get_display(indev);

	if (s_press.g.dir == GESTURE_LEFT || s_press.g.dir == GESTURE_RIGHT)
		return lv_display_get_horizontal_resolution(disp);
	return lv_display_get_vertical_resolution(disp);
}

/* The transition's progress: how much of the way the drag has got, rounded so that the page moves
 * by as many px as the finger, but for what it is behind */
static int32_t progress(lv_indev_t *indev)
{
	int32_t all = full(indev);
	int32_t d = s_press.dist + s_press.more - s_behind.value;

	if (d <= 0)
		return 0;
	if (d >= all)
		return TR_ONE;
	return (int32_t)(((int64_t)d * TR_ONE + all - 1) / all);
}

/* Whether a finger has gone so far from one place to the other */
static bool apart(lv_point_t a, lv_point_t b, int32_t px)
{
	return LV_ABS(a.x - b.x) >= px || LV_ABS(a.y - b.y) >= px;
}

/*
 * A point of the press, made at t. Points LVGL reads together may have been made in the same ms:
 * the last of them is where the finger was then. Where it pressed is kept apart
 */
static void track(lv_point_t at, uint32_t t)
{
	unsigned int i = s_press.n;

	if (i < 2 || s_press.points[(i - 1) % POINTS].t != t)
		s_press.n++;
	else
		i--;
	s_press.points[i % POINTS].t = t;
	s_press.points[i % POINTS].at = at;
	s_press.at = at;
	s_press.dist = along(at);
	if (apart(at, s_press.g.start, CONFIG_JANUS_GESTURE_SLOP_PX))
		s_press.far = true;
	if (apart(at, s_press.g.start, CONFIG_JANUS_GESTURE_TAP_PX))
		s_press.away = true;
	if (apart(at, s_press.rest, CONFIG_JANUS_GESTURE_SLOP_PX)) {
		s_press.rest = at;
		s_press.used = t;
	}
}

bool gesture_taps(void)
{
	uint32_t last = s_press.points[(s_press.n - 1) % POINTS].t;

	if (s_press.away || (s_press.ours && !s_press.drag))
		return false;
	/* One that pushes something on by a few px takes its time over it */
	return !s_press.far || last - s_press.t0 < CONFIG_JANUS_GESTURE_HOLD_MS;
}

/*
 * How fast the drag went over its last ms, up to its last point, in px/s: from the last point made
 * before them. A press younger than that counts as a finger that lay still before
 */
static int32_t speed(uint32_t ms)
{
	uint32_t now = s_press.points[(s_press.n - 1) % POINTS].t, dt = 0;
	int32_t from = 0;

	for (unsigned int i = 1; i <= LV_MIN(s_press.n, POINTS) && dt < ms; i++) {
		dt = now - s_press.points[(s_press.n - i) % POINTS].t;
		from = along(s_press.points[(s_press.n - i) % POINTS].at);
	}
	return (int64_t)(s_press.dist - from) * 1000 / LV_MAX(dt, ms);
}

/*
 * Whether a drag let go of goes all the way. A flick does, or goes back, the way it went last,
 * however short it was: it kept up its speed and still has it. Any other goes by how far it got
 */
static bool commits(lv_indev_t *indev)
{
	int32_t flick = speed(FLICK_MS), last = speed(SPEED_MS);

	if (LV_MIN(flick, last) >= CONFIG_JANUS_GESTURE_FLICK_PX_S)
		return true;
	if (LV_MAX(flick, last) <= -CONFIG_JANUS_GESTURE_FLICK_PX_S)
		return false;
	return (s_press.dist + s_press.more) * 100 > CONFIG_JANUS_GESTURE_COMMIT_PCT * full(indev);
}

/* The edge a drag that way goes away from, and how far from it the finger went down */
static enum gesture_edge edge_behind(lv_indev_t *indev, enum gesture_dir dir, int32_t *in)
{
	lv_display_t *disp = lv_indev_get_display(indev);
	lv_point_t at = s_press.g.start;

	switch (dir) {
	case GESTURE_LEFT:
		*in = lv_display_get_horizontal_resolution(disp) - 1 - at.x;
		return GESTURE_EDGE_RIGHT;
	case GESTURE_RIGHT:
		*in = at.x;
		return GESTURE_EDGE_LEFT;
	case GESTURE_UP:
		*in = lv_display_get_vertical_resolution(disp) - 1 - at.y;
		return GESTURE_EDGE_BOTTOM;
	default:
		*in = at.y;
		return GESTURE_EDGE_TOP;
	}
}

/*
 * The press is the gesture's: LVGL is told to forget it and to ignore it until it lets go, which
 * also ends what LVGL started with it (pressed state, a scroll, a long press); its object gets
 * LV_EVENT_INDEV_RESET
 */
static void take(lv_indev_t *indev)
{
	lv_indev_reset(indev, NULL);
	lv_indev_wait_release(indev);
}

/* The receiver has the press, of which LVGL may not have been told yet */
static void own(lv_indev_t *indev)
{
	s_press.ours = true;
	if (!s_press.kept)
		take(indev);
}

/* The trial is over without a drag: the page is in its place again, at once for whoever asks, and
 * its pictures go back there */
static void spring_back(void)
{
	struct tr_run *run = s_press.run;

	s_press.run = NULL;
	s_press.more = 0;
	gui_motion_stop(&s_behind);
	tr_fling(run, false, 0);
	if (tr_serial(run) == s_press.serial)
		tr_settle(run);
}

/* No drag comes of the press at an edge */
static void gone(void)
{
	struct gesture g = { .dir = GESTURE_GONE, .start = s_press.g.start };

	if (!s_press.near)
		return;
	s_press.near = false;
	(void)s_begin(&g);
}

/* Still for long enough: ask the receiver once whether it takes the hold */
static void hold(lv_indev_t *indev)
{
	struct gesture g = { .dir = GESTURE_HOLD,
			     .edge = GESTURE_EDGE_NONE,
			     .start = s_press.g.start };

	if (s_press.run != NULL)
		spring_back();
	settle_pending();
	if (s_begin(&g) == NULL) {
		s_press.held = true;
		return;
	}
	s_press.decided = true;
	own(indev);
	gone();
}

static bool is_run(const struct tr_run *run)
{
	return run != NULL && run != GESTURE_TAKEN && run != GESTURE_LATER;
}

/* What the finger drags goes where it has it by now */
static void drag(void)
{
	int32_t to = progress(s_indev);

	tr_drag(s_press.run, to);
	if (to > 0)
		record_moved();
}

/* A frame on the way to the finger, which may itself lie still */
static void catching(void *owner, int32_t value, bool final)
{
	(void)owner;
	(void)value;
	if (s_press.run == NULL || tr_serial(s_press.run) != s_press.serial)
		return;
	drag();
	if (final)
		record_caught();
}

/*
 * What is behind the finger goes to it from here on, fast at first, and as if it had begun a frame
 * ago: the next one shows that it has
 */
static void catch_up(void)
{
	const int32_t all = CONFIG_JANUS_GESTURE_CATCH_MS, gone = CONFIG_LV_DEF_REFR_PERIOD;
	int32_t behind = s_behind.value;

	if (behind == 0 || all <= gone) {
		gui_motion_set(&s_behind, 0, 0);
		drag();
		record_caught();
		return;
	}
	gui_motion_set(&s_behind, behind - behind * gone / all, -behind * 1000 / all);
	drag();
	gui_motion_to(&s_behind, 0, (uint32_t)(all - gone), catching, NULL);
}

/*
 * The drag has something to move from here on. What is there at once goes by as much as the finger;
 * what is late begins where it is, behind by all the way the finger has made without it
 */
static void follow(struct tr_run *run, bool late)
{
	s_press.run = run;
	s_press.serial = tr_serial(run);
	s_press.more = tr_behind(run, s_press.g.start);
	gui_motion_set(&s_behind, LV_MAX(0, s_press.more + (late ? s_press.dist : 0)), 0);
	/* One that may still tap only shows that it is there */
	if (s_press.decided)
		catch_up();
	else
		drag();
}

/*
 * Ask the receiver for the drag, at first, and again while it has nothing to follow the finger yet
 */
static void ask(lv_indev_t *indev)
{
	bool first = !s_press.later;
	struct tr_run *run;

	s_press.g.again = !first;
	run = s_begin(&s_press.g);
	s_press.later = run == GESTURE_LATER;
	if (first || !s_press.later)
		record_asked(&s_press.g, run);
	if (run != NULL && first)
		own(indev);
	/* Without a transition nothing follows the finger */
	if (is_run(run))
		follow(run, !first);
}

/* The widget LVGL has pressed, or NULL. One without a press lock may have lost the finger since,
 * and be gone */
static lv_obj_t *widget(void)
{
	return s_widget != NULL && lv_obj_is_valid(s_widget) ? s_widget : NULL;
}

/*
 * The widget LVGL has pressed no longer looks it, as when LVGL begins to scroll: the finger taps
 * nothing any more. One that holds a value has it under the finger all the same. Whoever took the
 * drag has had LVGL forget the press, and there is no such widget
 */
static void unpress(void)
{
	lv_obj_t *obj = widget();

	if (obj != NULL && !lv_obj_is_editable(obj))
		lv_obj_remove_state(obj, LV_STATE_PRESSED);
}

/* Which way the finger has gone, by the larger of its moves across and down; or away from the edge
 * it went down at, if the receiver wants that also of one that goes up to twice as far aside: a
 * finger that comes over the rim does not go straight */
static enum gesture_dir direction(void)
{
	int32_t dx = s_press.at.x - s_press.g.start.x;
	int32_t dy = s_press.at.y - s_press.g.start.y;
	bool across = s_press.lean == GESTURE_LEFT || s_press.lean == GESTURE_RIGHT;

	if (s_press.leans && 2 * toward(s_press.lean, s_press.at) > LV_ABS(across ? dy : dx))
		return s_press.lean;
	if (LV_ABS(dx) > LV_ABS(dy))
		return dx < 0 ? GESTURE_LEFT : GESTURE_RIGHT;
	return dy < 0 ? GESTURE_UP : GESTURE_DOWN;
}

/* Whether what LVGL has pressed goes along with the finger that way itself: the drag is its */
static bool followed(enum gesture_dir dir)
{
	lv_obj_t *obj = widget();

	return obj != NULL &&
	       target_follows(obj, dir == GESTURE_LEFT || dir == GESTURE_RIGHT ? LV_DIR_HOR :
										 LV_DIR_VER);
}

/* The press goes that way, whether that makes it a drag yet or not */
static void head(lv_indev_t *indev, enum gesture_dir dir)
{
	s_press.g.dir = dir;
	s_press.g.edge = edge_behind(indev, dir, &s_press.g.in);
	if (s_press.g.in >= CONFIG_JANUS_GESTURE_EDGE_PX)
		s_press.g.edge = GESTURE_EDGE_NONE;
	settle_pending();
	s_press.dist = along(s_press.at);
}

/* The press has moved a little, clearly one way: what a drag that way would move follows already */
static void try_out(lv_indev_t *indev)
{
	int32_t dx = LV_ABS(s_press.at.x - s_press.g.start.x);
	int32_t dy = LV_ABS(s_press.at.y - s_press.g.start.y);
	struct tr_run *run;

	if (s_press.tried || LV_MAX(dx, dy) < CONFIG_JANUS_GESTURE_FOLLOW_PX ||
	    LV_MAX(dx, dy) < 2 * LV_MIN(dx, dy))
		return;
	s_press.tried = true;
	if (dy > dx)
		gui_scroll_touch(widget(), true);
	if (followed(direction()))
		return;
	head(indev, direction());
	s_press.g.trial = true;
	run = s_begin(&s_press.g);
	record_asked(&s_press.g, run);
	s_press.g.trial = false;
	if (is_run(run))
		follow(run, false);
}

/* The press moved far enough: ask the receiver whether it takes the drag, unless what it has moves
 * that way already */
static void decide(lv_indev_t *indev)
{
	enum gesture_dir dir = direction();

	s_press.decided = s_press.drag = true;
	if (s_press.run != NULL && dir == s_press.g.dir) {
		own(indev);
		catch_up();
		return;
	}
	if (s_press.run != NULL)
		spring_back();
	if (followed(dir))
		return;
	head(indev, dir);
	ask(indev);
}

/*
 * The finger lets go where it still taps. What has followed it goes back. LVGL makes a click of its
 * own of a press it still has, and has scrolled nothing with; of any other it gets one now
 */
static void tap(lv_indev_t *indev, const lv_indev_data_t *data, uint32_t t)
{
	if (s_press.run != NULL)
		spring_back();
	s_press.later = false;
	if (s_press.kept) {
		/* keep() tells of all of it */
		s_press.ours = false;
		return;
	}
	if (s_tap.obj == NULL || lv_indev_get_mode(indev) == LV_INDEV_MODE_EVENT ||
	    !(s_press.ours || lv_indev_get_scroll_obj(indev) != NULL))
		return;
	s_tap.left = TAP_PRESS;
	s_tap.t = t;
	s_tap.more = data->continue_reading;
	s_tap.still = true;
	lv_indev_set_scroll_throw(indev, 100);
}

/* Whether a drag away from an edge, as near as the finger went down to it, could be the
 * receiver's */
static bool at_edge(lv_indev_t *indev)
{
	static const enum gesture_dir away[4] = { GESTURE_LEFT, GESTURE_RIGHT, GESTURE_UP,
						  GESTURE_DOWN };
	struct gesture g = { .dir = GESTURE_PRESS, .start = s_press.g.start };
	struct tr_run *said;

	for (size_t i = 0; CONFIG_JANUS_GESTURE_EDGE_WAIT_MS && i < 4; i++) {
		g.edge = edge_behind(indev, away[i], &g.in);
		said = s_begin(&g);
		if (said == NULL)
			continue;
		s_press.leans = said == GESTURE_SLANTED;
		s_press.lean = away[i];
		return true;
	}
	return false;
}

/* The finger has let go of the transition: it goes all the way, or back, on from its speed */
static void let_go(lv_indev_t *indev, bool commit, int32_t v)
{
	if (GESTURE_LOG)
		LOG_INF("gesture: let go %d px on at %d px/s: %s", (int)s_press.dist, (int)v,
			commit ? "goes all the way" : "goes back");
	record_let_go(s_press.dist, v, commit);
	released = s_press.run;
	release_id = s_press.serial;
	s_press.run = NULL;
	gui_motion_stop(&s_behind);
	tr_fling(released, commit, (int64_t)v * TR_ONE / full(indev));
}

/* Whether a contact made at t was there before the screen was lit. A point may have waited to be
 * read since, but not for long */
static bool before_light(uint32_t t)
{
	return !s_lit || (lv_tick_elaps(s_lit_at) < 1000 && (int32_t)(t - s_lit_at) < 0);
}

/* The finger lets go, at the point read last */
static void lift(lv_indev_t *indev, const lv_indev_data_t *data, uint32_t t)
{
	bool commit;

	if (gesture_taps()) {
		tap(indev, data, t);
		return;
	}
	/* It has been a tap that moved a little, but for a last point far away */
	if (s_press.run != NULL && !s_press.decided)
		own(indev);
	if (s_press.run == NULL && !s_press.later)
		return;
	s_press.v = speed(SPEED_MS);
	if (s_press.later)
		ask(indev);
	commit = commits(indev);
	if (s_press.run != NULL)
		let_go(indev, commit, s_press.v);
	else if (commit)
		s_press.let_go = lv_tick_get();
	else
		s_press.later = false;
}

static void see(lv_indev_t *indev, const lv_indev_data_t *data)
{
	bool pressed = data->state == LV_INDEV_STATE_PRESSED;
	/* When the point was made, if the device says; LVGL takes it as now otherwise */
	uint32_t t = data->timestamp != 0 ? data->timestamp : lv_tick_get();

	if (s_press.run && tr_serial(s_press.run) != s_press.serial)
		s_press.run = NULL;
	if (pressed && !s_press.down) {
		settle_pending();
		gone();
		s_tap.obj = NULL;
		memset(&s_press, 0, sizeof(s_press));
		gui_motion_stop(&s_behind);
		s_press.down = true;
		s_press.g.start = s_press.rest = data->point;
		s_press.t0 = s_press.used = t;
		record_press(data->point, t);
		track(data->point, t);
		if (before_light(t)) {
			s_press.stray = s_press.kept = true;
			s_press.decided = s_press.ours = true;
			return;
		}
		s_press.kept = s_press.near = at_edge(indev);
		still_touch();
		return;
	}
	if (!pressed) {
		predict_hold(false);
		if (!s_press.down)
			return;
		s_press.down = false;
		track(data->point, t);
		record_point(data->point, t);
		lift(indev, data, t);
		record_lift();
		if (!s_press.later)
			gone();
		return;
	}
	track(data->point, t);
	record_point(data->point, t);
	if (s_press.run != NULL)
		drag();
	else if (s_press.later)
		ask(indev);
	if (s_press.away)
		unpress();
	if (s_press.decided)
		return;
	if (s_press.far) {
		predict_hold(false);
		decide(indev);
		return;
	}
	try_out(indev);
	/*
	 * Still near where it pressed. A point with others queued behind it counts at its own
	 * time, as they may move; the last one there is says where the finger is now, whenever it
	 * was made, as LVGL reads it again and again while the finger stays put
	 */
	if (!data->continue_reading)
		t = lv_tick_get();
	if (!s_press.held && t - s_press.t0 >= CONFIG_JANUS_GESTURE_HOLD_MS / 4)
		predict_hold(true);
	if (!s_press.held && t - s_press.t0 >= CONFIG_JANUS_GESTURE_HOLD_MS) {
		hold(indev);
		predict_hold(false);
	}
}

bool gesture_busy(void)
{
	return s_press.down && !s_press.stray &&
	       lv_tick_elaps(s_press.used) < CONFIG_JANUS_GESTURE_REST_MS &&
	       lv_tick_elaps(s_press.t0) < LONGEST_MS;
}

bool gesture_down(void)
{
	return s_press.down;
}

bool gesture_moved(void)
{
	return s_press.far;
}

void gesture_retry(void)
{
	if (!s_press.later)
		return;
	if (!s_press.down && lv_tick_elaps(s_press.let_go) >= KEPT_MS) {
		s_press.later = false;
		gone();
		return;
	}
	ask(s_indev);
	if (s_press.run != NULL && !s_press.down)
		let_go(s_indev, true, s_press.v);
	if (!s_press.down && !s_press.later)
		gone();
}

void gesture_cancel_contact(void)
{
	lv_indev_t *indev = lv_indev_get_next(NULL);

	predict_hold(false);
	s_press.later = false;
	s_press.kept = false;
	gone();
	/* A press LVGL has is still let go of */
	if (s_tap.left == TAP_PRESS)
		s_tap.left = TAP_NONE;
	if (!s_press.down)
		return;
	s_press.decided = s_press.away = true;
	if (s_press.run && tr_serial(s_press.run) == s_press.serial)
		tr_finish(s_press.run);
	s_press.run = NULL;
	gui_motion_stop(&s_behind);
	for (; indev; indev = lv_indev_get_next(indev)) {
		if (lv_indev_get_type(indev) != LV_INDEV_TYPE_POINTER)
			continue;
		lv_indev_reset(indev, NULL);
		lv_indev_wait_release(indev);
	}
}

void gesture_screen(bool lit)
{
	if (lit && !s_lit)
		s_lit_at = lv_tick_get();
	s_lit = lit;
	if (lit)
		return;
	gesture_cancel_contact();
	s_press.stray = s_press.down;
}

/*
 * A press that LVGL has not been told of: LVGL goes on seeing no finger while it may become a drag
 * from the edge, and for good once it is one. Otherwise it gets the press now, where the finger
 * went down, and the point just read after it, in the same read.
 */
static void keep(lv_indev_data_t *data, lv_point_t before)
{
	bool down = data->state == LV_INDEV_STATE_PRESSED;
	uint32_t t = data->continue_reading && data->timestamp ? data->timestamp : lv_tick_get();

	if (s_press.ours ||
	    (down && !s_press.decided &&
	     (s_press.run != NULL || t - s_press.t0 < CONFIG_JANUS_GESTURE_EDGE_WAIT_MS))) {
		data->point = before;
		data->state = LV_INDEV_STATE_RELEASED;
		s_press.kept = down;
		return;
	}
	s_press.kept = false;
	s_next = *data;
	s_waits = true;
	data->point = s_press.g.start;
	data->state = LV_INDEV_STATE_PRESSED;
	data->timestamp = s_press.t0;
	data->continue_reading = true;
}

/*
 * What LVGL gets of a tap that had begun to drag, right after the release of that: a press where
 * the widget is now that the finger had pressed, on the same point of it, and the release. False if
 * there is nothing left to tell, also as the widget is gone from there
 */
static bool tap_again(lv_indev_t *indev, lv_indev_data_t *data)
{
	lv_display_t *disp = lv_indev_get_display(indev);
	lv_area_t area;

	if (s_tap.left == TAP_PRESS) {
		s_tap.left = TAP_NONE;
		if (!lv_obj_is_valid(s_tap.obj))
			return false;
		lv_obj_get_coords(s_tap.obj, &area);
		data->point.x = area.x1 + s_tap.in.x;
		data->point.y = area.y1 + s_tap.in.y;
		if (target_at(disp, data->point) != s_tap.obj)
			return false;
		s_tap.left = TAP_RELEASE;
		data->state = LV_INDEV_STATE_PRESSED;
		data->continue_reading = true;
		s_shift = (lv_point_t){ 0, 0 };
	} else if (s_tap.left == TAP_RELEASE) {
		s_tap.left = TAP_NONE;
		data->state = LV_INDEV_STATE_RELEASED;
		data->continue_reading = s_tap.more;
	} else {
		return false;
	}
	data->timestamp = s_tap.t;
	s_told = s_tap.left == TAP_RELEASE;
	return true;
}

/* LVGL is told of the press where what the finger wants is, and so of all its points */
static void aim(lv_indev_t *indev, lv_indev_data_t *data)
{
	lv_display_t *disp = lv_indev_get_display(indev);
	bool down = data->state == LV_INDEV_STATE_PRESSED;
	lv_point_t to;

	if (down && !s_told) {
		to = target_for(disp, data->point);
		s_shift.x = to.x - data->point.x;
		s_shift.y = to.y - data->point.y;
	}
	if (down || s_told) {
		data->point.x = LV_CLAMP(0, data->point.x + s_shift.x,
					 lv_display_get_horizontal_resolution(disp) - 1);
		data->point.y = LV_CLAMP(0, data->point.y + s_shift.y,
					 lv_display_get_vertical_resolution(disp) - 1);
	}
	s_told = down;
}

static void read_pointer(lv_indev_t *indev, lv_indev_data_t *data)
{
	lv_point_t before = data->point;

	if (tap_again(indev, data))
		return;
	if (s_tap.still) {
		s_tap.still = false;
		lv_indev_set_scroll_throw(indev, LV_INDEV_DEF_SCROLL_THROW);
	}
	if (s_waits) {
		s_waits = false;
		*data = s_next;
	} else {
		s_read(indev, data);
		see(indev, data);
		if (s_press.kept)
			keep(data, before);
	}
	aim(indev, data);
	/* The rest of a tap follows in the same read */
	data->continue_reading |= s_tap.left != TAP_NONE;
}

/*
 * LVGL tells the device's handlers before the widget's, which change its look: that shows with the
 * next frame. A finger that taps nothing any more lets go of its widget: having LVGL forget
 * the press here keeps back the event it is about to send and those that follow it. The widget has
 * its LV_EVENT_RELEASED by the time of a click, but for one that a release checks. Nor is it held,
 * but the press goes on for what uses the movement: that event alone is kept back
 */
static void touched(lv_event_t *e)
{
	lv_event_code_t code = lv_event_get_code(e);
	lv_indev_t *indev = lv_event_get_current_target(e);
	lv_obj_t *obj = lv_event_get_param(e);
	lv_area_t area;

	switch (code) {
	case LV_EVENT_PRESSED:
		s_widget = s_tap.obj = obj;
		if (obj != NULL) {
			lv_obj_get_coords(obj, &area);
			lv_indev_get_point(indev, &s_tap.in);
			s_tap.in.x -= area.x1;
			s_tap.in.y -= area.y1;
		}
		gui_still_changed(obj);
		gui_scroll_touch(obj, false);
		break;
	case LV_EVENT_RELEASED:
		s_widget = NULL;
		gui_still_changed(obj);
		if (!gesture_taps() && obj != NULL && lv_obj_is_checkable(obj))
			lv_indev_reset(indev, NULL);
		break;
	case LV_EVENT_SHORT_CLICKED:
	case LV_EVENT_CLICKED:
		if (!gesture_taps())
			lv_indev_reset(indev, NULL);
		break;
	case LV_EVENT_LONG_PRESSED:
	case LV_EVENT_LONG_PRESSED_REPEAT:
		if (s_press.far && obj != NULL && !lv_obj_is_editable(obj))
			lv_indev_stop_processing(indev);
		break;
	case LV_EVENT_INDEV_RESET:
		/* It has lost the pressed look by now, perhaps on a page that a slide has hidden */
		s_widget = NULL;
		gui_still_changed(obj);
		break;
	default:
		break;
	}
}

int gesture_init(gesture_begin_cb begin)
{
	static const lv_event_code_t events[] = {
		LV_EVENT_PRESSED,     LV_EVENT_RELEASED,     LV_EVENT_SHORT_CLICKED,
		LV_EVENT_CLICKED,     LV_EVENT_LONG_PRESSED, LV_EVENT_LONG_PRESSED_REPEAT,
		LV_EVENT_INDEV_RESET,
	};
	lv_indev_t *indev = lv_indev_get_next(NULL);

	if (begin == NULL || s_begin != NULL)
		return -1;
	while (indev != NULL && lv_indev_get_type(indev) != LV_INDEV_TYPE_POINTER)
		indev = lv_indev_get_next(indev);
	if (indev == NULL)
		return 1;
	s_begin = begin;
	s_indev = indev;
	s_read = lv_indev_get_read_cb(indev);
	lv_indev_set_read_cb(indev, read_pointer);
	for (size_t i = 0; i < sizeof(events) / sizeof(events[0]); i++)
		lv_indev_add_event_cb(indev, touched, events[i], NULL);
	return 0;
}
