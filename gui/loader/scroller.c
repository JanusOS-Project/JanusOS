// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The scroller of an element (loader/scroller.h; docs/architecture/input.md, "How content moves").
 *
 * A turn of the crown moves the content through a position that follows it (gui/follow.h). A finger
 * is LVGL's: it finds what to scroll, moves it and throws it. LVGL takes the content past an end,
 * too, by a quarter of the way the finger goes, and tells so with LV_EVENT_SCROLL before anything
 * is drawn: there the scroller puts the content where it belongs. Of a throw it takes over what is
 * left as it runs past an end.
 *
 * All positions here are in 1/256 px from the start of the content. Past an end there are two: the
 * way the crown or the finger has gone, and the shorter one the content shows.
 */
#include "loader/scroller.h"

#include "gui/follow.h"
#include "gui/motion.h"
#include "gui/scroll.h"
#include "gui/ticks.h"
#include "osal/osal.h"

#include <stdlib.h>

#define ONE GUI_FOLLOW_ONE
/* Contacts in a detent */
#define DETENT 4
/* A finger that has not moved for so long lets the content go at rest. No panel reports one more
 * often than every so many ms: two steps closer together are one report's */
#define STILL_MS  50
#define REPORT_MS 8
/* Farther than any content, however many contacts come at once, in px */
#define FARTHEST (1 << 20)

/* Text holds the eye: closer than the launcher's grid. A slow turn still shows hardly a frame with
 * the content nearly still, and it is about a detent behind at most until the turn is very fast */
static const struct gui_follow_pace s_turn = { .share = 190, .least = 160, .most = 570 };
/* Back from past an end, which takes six of the spring's time constants */
#define BACK_MS 270
static const struct gui_follow_pace s_back = { .share = 100, .least = BACK_MS, .most = BACK_MS };

struct scroller {
	lv_obj_t *obj;
	struct gui_motion motion;
	/* Where the content is, and goes */
	struct gui_follow at;
	struct scroller_turns turns;
	bool across;
	/* What the motion is: a turn that is not over; the way back from past an end, or to a
	 * child; or a finger that holds the content past an end */
	bool turning, returning, held;
	/* The contacts of the turn, one way, and which way the crown or the finger went last */
	int32_t turned;
	int8_t way;
	/* The end the crown takes the content past, -1 or 1, until it rests; 0 for none, and for
	 * less than a whole detent */
	int8_t into;
	/* The finger: where it was seen last along the content, in px; how far it has taken the
	 * content; and the speed it gives it, in 1/65536 px a ms, as of when */
	int32_t finger;
	int32_t pulled;
	int32_t speed;
	uint32_t moved;
	/* The marks, and where they are counted from, either way: a position, or a child's number,
	 * and the mark there */
	struct gui_ticks ticks;
	int32_t origin, counted;
	/* Where a motion has left the content, in px; none after a finger has had it */
	int32_t left;
};

/* The one whose content is being moved here: what LVGL tells of that is no news to it */
static const struct scroller *s_moving;

static void event(lv_event_t *e);
static void step(void *owner, int32_t now, bool last);

static struct scroller *scroller_of(lv_obj_t *obj)
{
	uint32_t n = lv_obj_get_event_count(obj);

	for (uint32_t i = 0; i < n; i++) {
		lv_event_dsc_t *d = lv_obj_get_event_dsc(obj, i);

		if (lv_event_dsc_get_cb(d) == event)
			return lv_event_dsc_get_user_data(d);
	}
	return NULL;
}

int32_t scroller_position(const lv_obj_t *obj, bool across)
{
	return across ? lv_obj_get_scroll_left(obj) : lv_obj_get_scroll_top(obj);
}

int32_t scroller_limit(const lv_obj_t *obj, bool across)
{
	int32_t most = across ? lv_obj_get_scroll_left(obj) + lv_obj_get_scroll_right(obj) :
				lv_obj_get_scroll_top(obj) + lv_obj_get_scroll_bottom(obj);

	return LV_MAX(most, 0);
}

static int32_t position(const struct scroller *s)
{
	return scroller_position(s->obj, s->across) * ONE;
}

static int32_t limit(const struct scroller *s)
{
	return scroller_limit(s->obj, s->across) * ONE;
}

/* Which end a position is past, -1 or 1, or 0 */
static int past(int32_t at, int32_t most)
{
	return (at > most) - (at < 0);
}

/* The end nearest to a position past one, or the position itself */
static int32_t within(int32_t at, int32_t most)
{
	return LV_CLAMP(0, at, most);
}

/* ------------------------------------------------------------------ past an end */

/* The farthest the content goes past an end, which it never quite reaches */
static int32_t stretch(const struct scroller *s)
{
	int32_t view = s->across ? lv_obj_get_width(s->obj) : lv_obj_get_height(s->obj);

	return LV_MAX(view / SCROLLER_STRETCH, 1) * ONE;
}

/* Where the content shows for a way gone: as far within it, ever less past an end */
static int32_t resisted(const struct scroller *s, int32_t way, int32_t most)
{
	int32_t end = within(way, most), range = stretch(s);
	int64_t over = abs(way - end);

	if (!lv_obj_is_scroll_elastic(s->obj))
		return end;
	return end + past(way, most) * (int32_t)(over * range / (range + over));
}

/* The way gone for where the content shows */
static int32_t gone(const struct scroller *s, int32_t shown, int32_t most)
{
	int32_t end = within(shown, most), range = stretch(s);
	/* Every way ends somewhere */
	int64_t over = LV_MIN(abs(shown - end), range / 16 * 15);

	return end + past(shown, most) * (int32_t)(over * range / (range - over));
}

/* ------------------------------------------------------------------ children */

/* The start of a child from the start of the content, in px; false for one that is no item, as a
 * hidden or floating one is none in LVGL's own scroll range */
static bool item(const struct scroller *s, uint32_t i, int32_t *start)
{
	lv_obj_t *child = lv_obj_get_child(s->obj, (int32_t)i);
	lv_area_t content, place;

	if (lv_obj_is_hidden(child) || lv_obj_is_floating(child))
		return false;
	lv_obj_get_content_coords(s->obj, &content);
	lv_obj_get_coords(child, &place);
	*start = s->across ? place.x1 - content.x1 : place.y1 - content.y1;
	*start += scroller_position(s->obj, s->across);
	return true;
}

/* The number of the item that starts nearest to a position, of two as near the one farther the way
 * the content goes, and its start as far as the content allows; -1 without items, and no start */
static int32_t nearest(const struct scroller *s, int32_t at, int32_t most, int32_t *start)
{
	int32_t from, away, best = INT32_MAX, found = -1, number = 0;

	for (uint32_t i = 0; i < lv_obj_get_child_count(s->obj); i++) {
		if (!item(s, i, &from))
			continue;
		from = within(from * ONE, most);
		away = abs(from - at);
		if (away < best || (away == best && s->way > 0 && from > *start)) {
			best = away;
			found = number;
			*start = from;
		}
		number++;
	}
	return found;
}

/* The way so many contacts on from another, a quarter of the way from one item to the next each.
 * Before the first item and after the last a detent is the step */
static int32_t along(const struct scroller *s, int32_t way, int phases)
{
	/* The items around the way, then around the place it goes to; quarters of an item, in
	 * 1/256, from the first one's start */
	int32_t start, first = 0, last = 0, before = 0, number = -1, quarters = 0;

	for (uint32_t i = 0; i < lv_obj_get_child_count(s->obj); i++) {
		if (!item(s, i, &start))
			continue;
		start *= ONE;
		if (++number == 0)
			first = start;
		else if (way >= last && way < start)
			quarters = (number - 1) * DETENT * ONE +
				   (int32_t)((int64_t)(way - last) * DETENT * ONE / (start - last));
		last = start;
	}
	if (number < 0)
		return way + phases * s->turns.step * (ONE / DETENT);
	if (way < first)
		quarters = (way - first) * DETENT / s->turns.step;
	else if (way >= last)
		quarters = number * DETENT * ONE + (way - last) * DETENT / s->turns.step;
	quarters += phases * ONE;
	if (quarters < 0)
		return first + quarters * s->turns.step / DETENT;
	if (quarters >= number * DETENT * ONE)
		return last + (quarters - number * DETENT * ONE) * s->turns.step / DETENT;
	number = -1;
	for (uint32_t i = 0; i < lv_obj_get_child_count(s->obj); i++) {
		if (!item(s, i, &start))
			continue;
		start *= ONE;
		if (++number > quarters / (DETENT * ONE))
			return before + (int32_t)((int64_t)(start - before) *
						  (quarters % (DETENT * ONE)) / (DETENT * ONE));
		before = start;
	}
	return last;
}

/* ------------------------------------------------------------------ what is felt */

/* Only the crown is felt here: a finger that moves content is on the content itself */

/* The mark a position is at: one is halfway through each detent of the crown, or each child, that
 * makes a pulse, counted from the origin either way */
static int32_t mark_at(const struct scroller *s, int32_t at, int32_t most)
{
	int32_t start, detents, pitch = s->turns.step * ONE;

	at = within(at, most);
	if (s->turns.snap) {
		detents = nearest(s, at, most, &start) - s->origin;
	} else {
		at -= s->origin;
		detents = (at + (at < 0 ? -pitch : pitch) / 2) / pitch;
	}
	return s->counted + detents / s->turns.every;
}

/* Count on from another place: something else has moved the content, or it is at an end */
static void count_from(struct scroller *s, int32_t at, int32_t most)
{
	int32_t start;

	at = within(at, most);
	s->origin = s->turns.snap ? nearest(s, at, most, &start) : at;
	s->counted = s->ticks.mark;
	/* An end that was felt is only so while the content is there */
	if ((s->ticks.end > 0 && at < most) || (s->ticks.end < 0 && at > 0))
		gui_ticks_start(&s->ticks, s->ticks.mark);
}

/* Whether a position is at the end something pushes on, or within a px of it */
static bool reaches(int32_t at, int into, int32_t most)
{
	return (into > 0 && at > most - ONE) || (into < 0 && at < ONE);
}

/*
 * Feel the content where it will be once the motor has started, and see whether it runs into an end
 * so soon after that a pulse now would swallow the end's: that one is felt alone.
 */
static void feel(struct scroller *s, int32_t soon, int32_t next, int into, int32_t most)
{
	uint32_t now = osal_time_ms();
	int32_t mark;

	if (!s->turns.every)
		return;
	if (reaches(soon, into, most)) {
		/* Too close after a pulse all the same, as the content was still gaining speed: the
		 * end's waits for a frame in which the motor can tell it from that one */
		if (s->ticks.end != into && s->ticks.felt &&
		    now - s->ticks.pulsed < CONFIG_JANUS_GUI_TICK_GAP_MS)
			return;
		gui_ticks_end(&s->ticks, into, now);
		count_from(s, into > 0 ? most : 0, most);
		return;
	}
	mark = mark_at(s, soon, most);
	if (!reaches(next, into, most))
		gui_ticks_pass(&s->ticks, mark, now);
	else if (mark != s->ticks.mark)
		gui_ticks_start(&s->ticks, mark);
}

/* ------------------------------------------------------------------ the motion */

/* The px the position is seen at */
static int32_t seen(const struct scroller *s)
{
	return (s->at.pos + ONE / 2) >> 8;
}

/* Put the content where the position is. Anything may listen to that, and may delete the object:
 * it is the last thing a caller does */
static void place(struct scroller *s)
{
	const struct scroller *was = s_moving;
	int32_t by = scroller_position(s->obj, s->across) - seen(s);

	if (!by)
		return;
	s_moving = s;
	lv_obj_scroll_by(s->obj, s->across ? by : 0, s->across ? 0 : by, LV_ANIM_OFF);
	s_moving = was;
}

/* Have step() called at each frame. Without memory for that the content goes where it would come to
 * rest, with the caller's place() */
static void run(struct scroller *s)
{
	if (!s->motion.active && !gui_motion_run(&s->motion, step, s))
		gui_follow_set(&s->at, within(s->at.target, limit(s)));
}

static void rest(struct scroller *s)
{
	gui_motion_stop(&s->motion);
	s->turning = s->returning = s->held = false;
	s->turned = 0;
	s->into = 0;
}

/* Go back to the end the content is past, at the speed it has. Of a speed outwards no more is taken
 * than half of the way there is brings to rest */
static void go_back(struct scroller *s, int32_t speed, int32_t most)
{
	int32_t end = within(s->at.pos, most), range = stretch(s);
	int64_t left = LV_MAX(range / 2 - abs(s->at.pos - end), 0);
	/* The spring goes a time constant's way at its first speed, divided by e */
	int32_t fastest = (int32_t)(left * (65536 / ONE) * 272 / 100 / (BACK_MS / 6));

	s->turning = s->held = false;
	s->returning = true;
	s->turned = 0;
	s->at.speed = LV_CLAMP(-fastest, speed, fastest);
	gui_follow_aim(&s->at, end, lv_tick_get());
	run(s);
}

/* The turn is over: back from past an end, or on to the nearest child. A quick turn may end before
 * the content has got to the end it is to go past: it gets there first */
static void turn_over(struct scroller *s, int32_t most, uint32_t now)
{
	int32_t to = s->at.target;

	if (past(to, most)) {
		if (past(s->at.pos, most))
			go_back(s, s->at.speed, most);
		return;
	}
	s->turning = false;
	s->turned = 0;
	if (s->turns.snap)
		(void)nearest(s, to, most, &to);
	if (to != s->at.target)
		gui_follow_aim(&s->at, to, now);
}

/* The device whose finger drags the content along, or whose throw moves it, and whether it is
 * down */
static lv_indev_t *finger(const struct scroller *s, bool *down)
{
	lv_dir_t way = s->across ? LV_DIR_HOR : LV_DIR_VER;

	for (lv_indev_t *i = lv_indev_get_next(NULL); i; i = lv_indev_get_next(i)) {
		if (lv_indev_get_scroll_obj(i) == s->obj && lv_indev_get_scroll_dir(i) == way) {
			*down = lv_indev_get_state(i) == LV_INDEV_STATE_PRESSED;
			return i;
		}
	}
	*down = false;
	return NULL;
}

/* Where a finger is along the content */
static int32_t finger_at(const struct scroller *s, const lv_indev_t *indev)
{
	lv_point_t p;

	lv_indev_get_point(indev, &p);
	return s->across ? p.x : p.y;
}

/* Note the speed a finger gives the content, half of it by its last step. The marks go on from
 * where it leaves it, for the next turn */
static void moves(struct scroller *s, int32_t from, int32_t to, int32_t most)
{
	uint32_t now = lv_tick_get(), took = now - s->moved;
	int32_t speed;

	if (to != from) {
		s->way = to > from ? 1 : -1;
		speed = (to - from) * (65536 / ONE) / (int32_t)LV_CLAMP(REPORT_MS, took, STILL_MS);
		s->speed = took > STILL_MS ? speed : (s->speed + speed) / 2;
		s->moved = now;
	}
	count_from(s, to, most);
}

/* The finger has moved to where it is now, and LVGL the content, if it has. Within the content that
 * is right; past an end it is the finger's way that counts */
static void drag(struct scroller *s, const lv_indev_t *indev)
{
	int32_t most = limit(s), was = s->at.pos, at = finger_at(s, indev);

	s->pulled = s->held ? s->pulled - (at - s->finger) * ONE : position(s);
	s->finger = at;
	gui_follow_set(&s->at, resisted(s, s->pulled, most));
	moves(s, was, s->at.pos, most);
	if (!past(s->pulled, most)) {
		rest(s);
	} else if (!s->held) {
		s->held = true;
		run(s);
	}
	place(s);
}

/* LVGL's throw goes on with the content; past an end the rest of it is taken over */
static void thrown(struct scroller *s)
{
	int32_t most = limit(s), was = s->at.pos, at = position(s);

	gui_follow_set(&s->at, resisted(s, at, most));
	moves(s, was, at, most);
	if (!past(at, most))
		return;
	lv_obj_set_scroll_momentum(s->obj, false);
	go_back(s, s->speed, most);
	place(s);
}

/* A finger begins to scroll: it has the content from here. The device tells the way it has gone
 * since its last report, which is yet to be scrolled */
static void take(struct scroller *s, const lv_indev_t *indev)
{
	int32_t most = limit(s);
	lv_point_t moved;

	rest(s);
	lv_obj_set_scroll_momentum(s->obj, true);
	lv_indev_get_vect(indev, &moved);
	s->finger = finger_at(s, indev) - (s->across ? moved.x : moved.y);
	gui_follow_set(&s->at, position(s));
	s->speed = 0;
	s->moved = lv_tick_get() - STILL_MS - 1;
	count_from(s, s->at.pos, most);
	s->left = INT32_MIN;
	/* Caught past an end, on its way back */
	if (past(s->at.pos, most)) {
		s->pulled = gone(s, s->at.pos, most);
		s->held = true;
		run(s);
	}
}

/* The finger lets go of content past an end: LVGL throws nothing */
static void let_go(struct scroller *s)
{
	lv_obj_set_scroll_momentum(s->obj, false);
	go_back(s, lv_tick_get() - s->moved > STILL_MS ? 0 : s->speed, limit(s));
	place(s);
}

/* A frame of the motion. LVGL tells of no step of a finger that it takes for nothing, such as one
 * of a px past an end, nor of a finger that is taken away from it: a gesture's */
static void step(void *owner, int32_t now, bool last)
{
	struct scroller *s = owner;
	int32_t most, soon, next;
	lv_indev_t *indev;
	bool down;

	(void)last;
	most = limit(s);
	if (s->held) {
		indev = finger(s, &down);
		if (!down)
			let_go(s);
		else if (finger_at(s, indev) != s->finger)
			drag(s, indev);
		return;
	}
	if (s->turning && !gui_follow_turning(&s->at, (uint32_t)now))
		turn_over(s, most, (uint32_t)now);
	gui_follow_step(&s->at, s->returning ? &s_back : &s_turn, (uint32_t)now);
	soon = gui_follow_ahead(&s->at, CONFIG_JANUS_GUI_TICK_LEAD_MS);
	next = gui_follow_ahead(&s->at,
				CONFIG_JANUS_GUI_TICK_LEAD_MS + CONFIG_JANUS_GUI_TICK_GAP_MS);
	feel(s, soon, next, s->into, most);
	/* Arrived, unless it is held there until the turn is over */
	if (!s->at.running && !(s->turning && (s->turns.snap || past(s->at.target, most)))) {
		rest(s);
		s->left = seen(s);
	}
	place(s);
}

/* ------------------------------------------------------------------ the crown */

void scroller_turn(lv_obj_t *obj, int phases)
{
	struct scroller *s = scroller_of(obj);
	uint32_t now = lv_tick_get();
	int32_t most, way, dir;
	bool down;

	if (!s || !phases)
		return;
	if (finger(s, &down)) {
		if (down)
			return;
		/* What is left of a throw is given up */
		lv_obj_set_scroll_momentum(obj, false);
	}
	/* Sizes settle the range and the children's places */
	lv_obj_update_layout(obj);
	lv_obj_stop_scroll_anim(obj);
	dir = phases > 0 ? 1 : -1;
	phases = LV_CLAMP(-FARTHEST / s->turns.step, phases, FARTHEST / s->turns.step);
	most = limit(s);
	if (!s->motion.active) {
		if (seen(s) != position(s) / ONE)
			gui_follow_set(&s->at, position(s));
		/* Of what has been moved since the last turn the first pulse is halfway through
		 * this one's first detent */
		if (s->left != position(s) / ONE)
			count_from(s, s->at.pos, most);
	}
	s->way = (int8_t)dir;
	/* On from where the crown has got to; from past an end only outwards */
	way = past(s->at.target, most) == dir ? gone(s, s->at.target, most) :
						within(s->at.target, most);
	way = s->turns.snap ? along(s, way, phases) : way + phases * s->turns.step * (ONE / DETENT);
	way = LV_CLAMP(-FARTHEST * ONE, way, FARTHEST * ONE);
	if (s->turned && (s->turned > 0) != (dir > 0))
		s->turned = 0;
	s->turned = LV_CLAMP(-DETENT, s->turned + phases, DETENT);
	/* Less than a detent into an end is not felt */
	s->into = abs(s->turned) == DETENT ? (int8_t)past(way, most) : 0;
	s->turning = true;
	s->returning = false;
	gui_follow_turn(&s->at, resisted(s, way, most), phases, now);
	/* Between two detents of a slow turn the content rests, but its picture is needed again */
	gui_scroll_keep(obj, GUI_FOLLOW_OVER_MS);
	run(s);
	place(s);
}

/* ------------------------------------------------------------------ the object */

static void event(lv_event_t *e)
{
	struct scroller *s = lv_event_get_user_data(e);
	lv_indev_t *indev;
	bool down;

	if (s_moving == s && lv_event_get_code(e) != LV_EVENT_DELETE)
		return;
	indev = finger(s, &down);
	switch (lv_event_get_code(e)) {
	case LV_EVENT_SCROLL_BEGIN:
		/* The finger's own, not one that something else begins meanwhile: LVGL is at work
		 * on the device */
		if (down && indev == lv_indev_active())
			take(s, indev);
		break;
	case LV_EVENT_SCROLL:
		if (down)
			drag(s, indev);
		else if (indev && !s->motion.active)
			thrown(s);
		else if (s->motion.active && past(s->at.pos, limit(s)))
			/* As content that changes its size does, which LVGL lays out within its
			 * ends */
			place(s);
		break;
	case LV_EVENT_SCROLL_THROW_BEGIN:
		if (s->held)
			let_go(s);
		break;
	case LV_EVENT_SCROLL_END:
		/* Of a throw, which tells its device, after LVGL has begun to scroll back itself */
		if (!lv_event_get_param(e))
			break;
		lv_obj_set_scroll_momentum(s->obj, true);
		if (s->motion.active)
			lv_obj_stop_scroll_anim(s->obj);
		break;
	case LV_EVENT_DELETE:
		gui_motion_stop(&s->motion);
		lv_free(s);
		break;
	default:
		break;
	}
}

bool scroller_by_design(const struct ui_node *node)
{
	const struct ui_field *scrollable = ui_field(node, UI_SCROLLABLE);
	const struct ui_field *crown = ui_field(node, UI_CROWN);

	/* The crown's Scroll is one even where no finger is to move it */
	if (scrollable && !(node->kind == UI_SCROLL && crown && crown->number))
		return scrollable->number;
	return node->kind == UI_SCROLL || node->kind == UI_LIST;
}

bool scroller_attach(lv_obj_t *obj, const struct ui_node *node)
{
	static const lv_event_code_t codes[] = {
		LV_EVENT_DELETE,     LV_EVENT_SCROLL_BEGIN,
		LV_EVENT_SCROLL,     LV_EVENT_SCROLL_THROW_BEGIN,
		LV_EVENT_SCROLL_END,
	};
	const struct ui_field *direction = ui_field(node, UI_DIRECTION);
	struct scroller *s;

	if (scroller_of(obj))
		return true;
	s = lv_malloc_zeroed(sizeof(*s));
	if (!s)
		return false;
	s->obj = obj;
	s->across = direction && !direction->number;
	s->turns.step = 1;
	/* The deletion's first: from there on the object owns it */
	if (!lv_obj_add_event_cb(obj, event, LV_EVENT_DELETE, s)) {
		lv_free(s);
		return false;
	}
	for (unsigned i = 1; i < sizeof(codes) / sizeof(codes[0]); i++) {
		if (!lv_obj_add_event_cb(obj, event, codes[i], s))
			return false;
	}
	return true;
}

void scroller_set_turns(lv_obj_t *obj, const struct scroller_turns *turns)
{
	struct scroller *s = scroller_of(obj);

	if (s)
		s->turns = *turns;
}
