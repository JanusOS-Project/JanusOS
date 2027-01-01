// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * gui tests: gestures. A pointer input device of the test's own, in event mode, is read once per
 * point the test feeds it; the page under the finger counts LVGL's clicks. The receiver either
 * leaves the press to LVGL or slides a second page in after the finger; a hold it counts apart,
 * and takes or not. A finger that moves on past the tap distance clicks nothing, checks nothing and
 * leaves no widget looking pressed, while those that use the movement have it. One that lets go
 * before taps, whatever has followed it, and one beside a target taps that, unless something else
 * that shows is nearer.
 */
#include "harness.h"

#include "gui/gesture.h"
#include "gui/gui.h"
#include "gui/target.h"
#include "gui/transition.h"

#include <stdio.h>
#include <string.h>

#define SLOP  CONFIG_JANUS_GESTURE_SLOP_PX
#define TAP   CONFIG_JANUS_GESTURE_TAP_PX
#define REACH CONFIG_JANUS_TARGET_REACH_PX
#define EDGE  CONFIG_JANUS_GESTURE_EDGE_PX
#define HOLD  CONFIG_JANUS_GESTURE_HOLD_MS
#define FRAME CONFIG_LV_DEF_REFR_PERIOD

static lv_indev_t *s_indev;
static lv_indev_data_t s_data;
static lv_obj_t *s_page[2];

static struct {
	/* Take drags, rather than leave them to LVGL */
	bool take;
	int n;
	struct gesture g;
	/* Take holds; how many it was asked about, and the last */
	bool take_hold;
	int holds;
	struct gesture hold;
	/* Take drags for nothing */
	bool nothing;
	/* Take a drag, but have no transition for it the next so many times it is asked */
	int later;
	/* Have one for a finger that has moved a little only; and how often it was asked for it */
	bool trial;
	int trials;
	/* A drag from the left edge can be taken: the widget there waits. How many presses there
	 * were for that, and how many of them it was told are over */
	bool edge;
	int near, gone;
	/* So far from it, or 0 for within EDGE; and also one that goes aside */
	int32_t reach;
	bool slanted;
} s_begin;

static struct {
	int clicks;
	int reset;
	int done;
	bool completed;
} s_got;

static void read_cb(lv_indev_t *indev, lv_indev_data_t *data)
{
	(void)indev;
	*data = s_data;
}

static void on_page(lv_event_t *e)
{
	if (lv_event_get_code(e) == LV_EVENT_CLICKED)
		s_got.clicks++;
	else if (lv_event_get_code(e) == LV_EVENT_INDEV_RESET)
		s_got.reset++;
}

static void on_done(void *user, bool completed)
{
	(void)user;
	s_got.done++;
	s_got.completed = completed;
}

/* The page that is not shown slides in over the one that is */
static struct tr_run *begin(const struct gesture *g)
{
	int in = lv_obj_is_hidden(s_page[0]) ? 0 : 1;

	if (g->dir == GESTURE_HOLD) {
		s_begin.holds++;
		s_begin.hold = *g;
		return s_begin.take_hold ? GESTURE_TAKEN : NULL;
	}
	if (g->dir == GESTURE_PRESS) {
		if (!s_begin.edge || g->edge != GESTURE_EDGE_LEFT ||
		    g->in >= (s_begin.reach ? s_begin.reach : EDGE))
			return NULL;
		s_begin.near++;
		return s_begin.slanted ? GESTURE_SLANTED : GESTURE_TAKEN;
	}
	if (g->dir == GESTURE_GONE) {
		s_begin.gone++;
		return NULL;
	}
	if (g->trial) {
		s_begin.trials++;
		if (!s_begin.trial)
			return NULL;
	} else {
		s_begin.n++;
	}
	s_begin.g = *g;
	if (s_begin.nothing)
		return g->trial ? NULL : GESTURE_TAKEN;
	if (!s_begin.take)
		return NULL;
	if (s_begin.later > 0) {
		s_begin.later--;
		return GESTURE_LATER;
	}
	return tr_start(s_page[in], s_page[!in], TR_FROM_RIGHT, TR_DRAG, on_done, NULL);
}

/* ms later, the finger at (x, y), or let go */
static void feed(uint32_t ms, int32_t x, int32_t y, bool pressed)
{
	if (ms > 0)
		osal_sleep_ms(ms);
	s_data.point.x = x;
	s_data.point.y = y;
	s_data.state = pressed ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
	lv_indev_read(s_indev);
}

/*
 * The finger at (x, y), or let go, at time t, read at once: as a pointer that keeps its points
 * gives them, one after another in a single read, each with the time it was made
 */
static void feed_at(uint32_t t, int32_t x, int32_t y, bool pressed)
{
	s_data.timestamp = t;
	feed(0, x, y, pressed);
	s_data.timestamp = 0;
}

/* A press at (x, y) moved by (dx, dy) in n steps of ms each, then let go */
static void drag(int32_t x, int32_t y, int32_t dx, int32_t dy, int n, uint32_t ms)
{
	feed(0, x, y, true);
	for (int i = 1; i <= n; i++)
		feed(ms, x + dx * i / n, y + dy * i / n, true);
	feed(ms, x + dx, y + dy, false);
}

static lv_obj_t *page(void)
{
	lv_obj_t *p = lv_obj_create(lv_screen_active());

	lv_obj_remove_style_all(p);
	lv_obj_set_size(p, LV_PCT(100), LV_PCT(100));
	lv_obj_set_style_bg_opa(p, LV_OPA_COVER, 0);
	lv_obj_set_scrollable(p, false);
	lv_obj_add_event_cb(p, on_page, LV_EVENT_ALL, NULL);
	return p;
}

/* A drag left to LVGL, from (x, y) by (dx, dy): which way and from which edge it was seen */
static void check_seen(int32_t x, int32_t y, int32_t dx, int32_t dy, enum gesture_dir dir,
		       enum gesture_edge edge)
{
	int n = s_begin.n;

	drag(x, y, dx, dy, 3, 20);
	CHECK_EQ(s_begin.n, n + 1);
	CHECK_EQ(s_begin.g.dir, dir);
	CHECK_EQ(s_begin.g.edge, edge);
	CHECK_EQ(s_begin.g.start.x, x);
	CHECK_EQ(s_begin.g.start.y, y);
}

static void check_lvgl(void)
{
	int32_t w = lv_display_get_horizontal_resolution(lv_display_get_default());
	int32_t h = lv_display_get_vertical_resolution(lv_display_get_default());
	int clicks;

	/* Too little to be a drag: a tap, the receiver never asked */
	drag(100, 100, SLOP - 1, -(SLOP - 1), 3, 20);
	CHECK_EQ(s_begin.n, 0);
	CHECK_EQ(s_got.clicks, 1);

	/* Left to LVGL, a press that moved clicks nothing, and the page hears of it at the lift */
	clicks = s_got.clicks;
	check_seen(100, 100, TAP, 0, GESTURE_RIGHT, GESTURE_EDGE_NONE);
	CHECK_EQ(s_got.clicks, clicks);
	CHECK_EQ(s_got.reset, 1);
	s_got.reset = 0;
	check_seen(100, 100, -SLOP, 0, GESTURE_LEFT, GESTURE_EDGE_NONE);
	check_seen(100, 100, 0, SLOP, GESTURE_DOWN, GESTURE_EDGE_NONE);
	check_seen(100, 100, 0, -SLOP, GESTURE_UP, GESTURE_EDGE_NONE);
	/* The larger move wins */
	check_seen(100, 100, SLOP + 1, -(SLOP + 2), GESTURE_UP, GESTURE_EDGE_NONE);
	check_seen(100, 100, -(SLOP + 2), SLOP + 1, GESTURE_LEFT, GESTURE_EDGE_NONE);

	/* Each edge, for a drag away from it, just inside it */
	check_seen(EDGE - 1, 100, 40, 0, GESTURE_RIGHT, GESTURE_EDGE_LEFT);
	check_seen(EDGE, 100, 40, 0, GESTURE_RIGHT, GESTURE_EDGE_NONE);
	check_seen(w - EDGE, 100, -40, 0, GESTURE_LEFT, GESTURE_EDGE_RIGHT);
	check_seen(w - EDGE - 1, 100, -40, 0, GESTURE_LEFT, GESTURE_EDGE_NONE);
	check_seen(100, EDGE - 1, 0, 40, GESTURE_DOWN, GESTURE_EDGE_TOP);
	check_seen(100, h - EDGE, 0, -40, GESTURE_UP, GESTURE_EDGE_BOTTOM);
	/* Towards the edge it is near is from none */
	check_seen(5, 100, -SLOP, 0, GESTURE_LEFT, GESTURE_EDGE_NONE);

	/* Asked once: turning another way later changes nothing */
	feed(0, 100, 100, true);
	feed(20, 100 + SLOP, 100, true);
	feed(20, 100 + SLOP, 160, true);
	feed(20, 40, 160, true);
	feed(20, 40, 160, false);
	CHECK_EQ(s_begin.g.dir, GESTURE_RIGHT);
	CHECK_EQ(s_begin.n, 14);
	s_got.reset = 0;
}

/* The events of one widget */
struct heard {
	int pressed, pressing, released, clicked, reset, changed, scrolled, held;
};

static void hear(lv_event_t *e)
{
	struct heard *h = lv_event_get_user_data(e);

	switch (lv_event_get_code(e)) {
	case LV_EVENT_PRESSED:
		h->pressed++;
		break;
	case LV_EVENT_PRESSING:
		h->pressing++;
		break;
	case LV_EVENT_RELEASED:
		h->released++;
		break;
	case LV_EVENT_SHORT_CLICKED:
	case LV_EVENT_SINGLE_CLICKED:
	case LV_EVENT_CLICKED:
		h->clicked++;
		break;
	case LV_EVENT_INDEV_RESET:
		h->reset++;
		break;
	case LV_EVENT_VALUE_CHANGED:
		h->changed++;
		break;
	case LV_EVENT_LONG_PRESSED:
	case LV_EVENT_LONG_PRESSED_REPEAT:
		h->held++;
		break;
	case LV_EVENT_SCROLL:
		h->scrolled++;
		break;
	default:
		break;
	}
}

/* A widget over the page, at (60, 60) and 120 by 60 px */
static lv_obj_t *widget(lv_obj_t *obj, struct heard *h)
{
	lv_obj_set_pos(obj, 60, 60);
	lv_obj_set_size(obj, 120, 60);
	lv_obj_add_event_cb(obj, hear, LV_EVENT_ALL, h);
	lv_obj_update_layout(lv_screen_active());
	*h = (struct heard){ 0 };
	return obj;
}

/*
 * A finger on a widget that moves on past the tap distance, and nobody takes the drag: it taps
 * nothing, and the widget stops looking pressed at once. What uses the movement goes on having it
 */
static void check_far(void)
{
	struct heard h;
	lv_obj_t *obj, *row;

	/* One that only takes taps, clicked by a finger that wobbles less than that */
	obj = widget(lv_obj_create(s_page[0]), &h);
	lv_obj_set_scrollable(obj, false);
	drag(90, 90, TAP - 1, TAP - 1, 2, 16);
	CHECK_EQ(h.clicked, 3);
	CHECK_EQ(h.reset, 0);
	CHECK_EQ(h.pressed, 1);
	h = (struct heard){ 0 };
	feed(0, 90, 90, true);
	feed(16, 90 + SLOP - 1, 90, true);
	CHECK(!gesture_moved());
	feed(16, 90 + TAP - 1, 90, true);
	CHECK(lv_obj_has_state(obj, LV_STATE_PRESSED));
	CHECK(gesture_moved());
	CHECK(gesture_taps());
	feed(16, 90 + TAP, 90, true);
	CHECK(!lv_obj_has_state(obj, LV_STATE_PRESSED));
	CHECK(!gesture_taps());
	/* Back where it was, within the widget: it counts once */
	feed(16, 90, 90, true);
	CHECK(!lv_obj_has_state(obj, LV_STATE_PRESSED));
	CHECK(gesture_moved());
	feed(16, 90, 90, false);
	CHECK(gesture_moved());
	CHECK(!gesture_taps());
	CHECK_EQ(h.pressing, 5);
	CHECK_EQ(h.released, 1);
	CHECK_EQ(h.clicked, 0);
	CHECK_EQ(h.reset, 1);
	/* So far within one point, that of the lift; and held for longer than a click */
	feed(0, 90, 90, true);
	feed(16, 90 + 5 * SLOP, 90, false);
	CHECK_EQ(h.clicked, 0);
	drag(90, 90, 0, SLOP, 1, HOLD);
	CHECK_EQ(h.clicked, 0);
	/* Nor is it held, however long the finger stays then; but the press goes on */
	h = (struct heard){ 0 };
	feed(0, 90, 90, true);
	feed(16, 90 + SLOP, 90, true);
	for (int i = 0; i < 4; i++)
		feed(HOLD, 90 + SLOP, 90, true);
	CHECK_EQ(h.pressing, 6);
	CHECK_EQ(h.held, 0);
	feed(16, 90 + SLOP, 90, false);
	CHECK_EQ(h.released, 1);
	CHECK_EQ(h.clicked, 0);
	/* One that has wobbled less is */
	feed(0, 90, 90, true);
	feed(16, 90 + SLOP - 1, 90, true);
	feed(HOLD, 90 + SLOP - 1, 90, true);
	CHECK(h.held > 0);
	feed(16, 90 + SLOP - 1, 90, false);
	h = (struct heard){ 0 };
	/* The next press is a tap as any */
	feed(0, 90, 90, true);
	CHECK(lv_obj_has_state(obj, LV_STATE_PRESSED));
	feed(16, 90, 90, false);
	CHECK_EQ(h.clicked, 3);
	/* Deleted under a finger that moves on */
	feed(0, 90, 90, true);
	lv_obj_delete(obj);
	feed(16, 90 + SLOP, 90, true);
	feed(16, 90 + SLOP, 90, false);

	/* One that a tap checks: it is by the release that LVGL does so */
	obj = widget(lv_switch_create(s_page[0]), &h);
	drag(90, 90, 40, 0, 2, 16);
	CHECK_EQ(h.changed, 0);
	CHECK(!lv_obj_has_state(obj, LV_STATE_CHECKED));
	CHECK(!lv_obj_has_state(obj, LV_STATE_PRESSED));
	drag(90, 90, TAP - 1, 0, 2, 16);
	CHECK_EQ(h.changed, 1);
	CHECK(lv_obj_has_state(obj, LV_STATE_CHECKED));
	lv_obj_delete(obj);

	/* One that holds a value has the finger: its state, its lift, and the value it leaves */
	obj = widget(lv_roller_create(s_page[0]), &h);
	lv_roller_set_options(obj, "1\n2\n3\n4\n5\n6\n7\n8", LV_ROLLER_MODE_NORMAL);
	feed(0, 100, 100, true);
	for (int i = 1; i <= 6; i++) {
		feed(16, 100, 100 - 8 * i, true);
		CHECK(lv_obj_has_state(obj, LV_STATE_PRESSED));
	}
	feed(16, 100, 52, false);
	CHECK_EQ(h.released, 1);
	CHECK_EQ(h.clicked, 0);
	CHECK(lv_roller_get_selected(obj) > 0);
	CHECK(!lv_obj_has_state(obj, LV_STATE_PRESSED));
	/* And the finger may rest on it, too */
	feed(0, 100, 100, true);
	feed(16, 100, 100 - SLOP, true);
	feed(HOLD, 100, 100 - SLOP, true);
	CHECK(h.held > 0);
	feed(16, 100, 100 - SLOP, false);
	lv_obj_delete(obj);

	/* A list scrolls, also under a finger that went across first, and its row is not clicked */
	obj = lv_obj_create(s_page[0]);
	lv_obj_remove_style_all(obj);
	lv_obj_set_size(obj, 200, 150);
	row = widget(lv_obj_create(obj), &h);
	lv_obj_set_height(row, 400);
	lv_obj_set_scrollable(row, false);
	lv_obj_update_layout(obj);
	feed(0, 90, 100, true);
	feed(16, 90 + SLOP + 2, 100, true);
	feed(16, 90 + SLOP + 2, 60, true);
	feed(16, 90 + SLOP + 2, 40, true);
	CHECK(lv_obj_get_scroll_y(obj) > 0);
	feed(16, 90 + SLOP + 2, 40, false);
	CHECK_EQ(h.clicked, 0);
	lv_obj_delete(obj);
}

static void check_taken(void)
{
	int32_t w = lv_display_get_horizontal_resolution(lv_display_get_default());
	int clicks = s_got.clicks, n = s_begin.n;
	uint32_t t0;

	s_begin.take = true;
	/* Slowly past a third: it goes all the way; LVGL let go of the press as it was taken */
	drag(200, 100, -(w * 2 / 5), 0, 8, 50);
	CHECK(tr_busy());
	feed(CONFIG_JANUS_TR_SLIDE_MS, 200, 100, false);
	gui_step();
	CHECK(!tr_busy());
	CHECK_EQ(s_got.done, 1);
	CHECK(s_got.completed);
	CHECK_EQ(s_got.clicks, clicks);
	CHECK_EQ(s_got.reset, 1);
	CHECK(!lv_obj_has_state(s_page[0], LV_STATE_PRESSED));
	CHECK(lv_obj_is_hidden(s_page[0]));

	/* Slowly, short of a third: back */
	drag(200, 100, -(w / 4), 0, 6, 50);
	osal_sleep_ms(CONFIG_JANUS_TR_SLIDE_MS);
	gui_step();
	CHECK_EQ(s_got.done, 2);
	CHECK(!s_got.completed);

	/* Back past its start, then let go: back */
	feed(0, 200, 100, true);
	feed(50, 100, 100, true);
	feed(50, 220, 100, true);
	feed(50, 220, 100, false);
	osal_sleep_ms(CONFIG_JANUS_TR_SLIDE_MS);
	gui_step();
	CHECK_EQ(s_got.done, 3);
	CHECK(!s_got.completed);

	/* As short, but a flick: all the way */
	drag(200, 100, -(w / 4), 0, 3, 10);
	CHECK(tr_busy());
	CHECK_EQ(s_got.done, 3);

	/*
	 * A press while it slides settles it there and then, while its pictures go on; the press
	 * is a tap of its own on the page
	 */
	feed(0, 100, 100, true);
	CHECK(tr_busy() && tr_for(s_page[0]) == NULL);
	CHECK_EQ(s_got.done, 4);
	CHECK(s_got.completed);
	CHECK(!lv_obj_is_hidden(s_page[0]));
	feed(20, 100, 100, false);
	CHECK_EQ(s_got.clicks, clicks + 1);
	CHECK_EQ(s_begin.n, n + 4);

	/*
	 * A flick whose points all come in one read, each with the time it was made, three of them
	 * in the same ms: by their own times it goes 50 px in 45 ms, short of a third, but fast
	 * enough to go all the way, if the way made within that ms counts
	 */
	t0 = lv_tick_get();
	feed_at(t0, 200, 100, true);
	feed_at(t0 + 5, 190, 100, true);
	feed_at(t0 + 10, 180, 100, true);
	feed_at(t0 + 10, 165, 100, true);
	feed_at(t0 + 10, 150, 100, true);
	feed_at(t0 + 45, 150, 100, false);
	CHECK(tr_busy());
	osal_sleep_ms(CONFIG_JANUS_TR_SLIDE_MS);
	gui_step();
	CHECK_EQ(s_got.done, 5);
	CHECK(s_got.completed);
	s_begin.take = false;
}

/* Where a drag that is let go of ends, by how it went last */
static void ends(bool completed, int line)
{
	int done = s_got.done;

	osal_sleep_ms(CONFIG_JANUS_TR_SLIDE_MS);
	gui_step();
	if (s_got.done != done + 1 || s_got.completed != completed || tr_busy())
		printf("  the drag before line %d\n", line);
	CHECK_EQ(s_got.done, done + 1);
	CHECK_EQ(s_got.completed, completed);
	CHECK(!tr_busy());
}

/*
 * What is a flick, and what is not: a finger that lies on the glass moves as it rolls on and off,
 * by more than a tap may, and in no time. Points every 16 ms, as the watch's touch panel makes them
 */
static void check_flick(void)
{
	int32_t w = lv_display_get_horizontal_resolution(lv_display_get_default());
	int32_t far = w * CONFIG_JANUS_GESTURE_COMMIT_PCT / 100;

	s_begin.take = true;
	/* At rest, then 24 px in the last two points before it leaves: 750 px/s, but no flick */
	feed(0, 200, 100, true);
	for (int i = 0; i < 10; i++)
		feed(16, 200, 100, true);
	feed(16, 200 - SLOP - 2, 100, true);
	feed(16, 200 - 2 * (SLOP + 2), 100, true);
	feed(16, 200 - 2 * (SLOP + 2), 100, false);
	ends(false, __LINE__);

	/* A short press that smears over the glass: no flick either */
	feed(0, 200, 100, true);
	feed(16, 200 - TAP, 100, true);
	feed(16, 200 - TAP, 100, false);
	ends(false, __LINE__);

	/* At rest, then a real one, as short as it gets */
	feed(0, 200, 100, true);
	for (int i = 0; i < 10; i++)
		feed(16, 200, 100, true);
	for (int i = 1; i <= 4; i++)
		feed(16, 200 - 18 * i, 100, true);
	feed(16, 200 - 18 * 4, 100, false);
	CHECK(18 * 4 < far);
	ends(true, __LINE__);

	/* Most of the way, then flicked back: back it goes, however far it was */
	feed(0, 200, 100, true);
	for (int i = 1; i <= 10; i++)
		feed(16, 200 - 18 * i, 100, true);
	for (int i = 1; i <= 5; i++)
		feed(16, 20 + 18 * i, 100, true);
	feed(16, 20 + 18 * 5, 100, false);
	CHECK(180 - 18 * 5 > far);
	ends(false, __LINE__);

	/* Fast, then stopped short, and let go of only then: by how far it got */
	feed(0, 200, 100, true);
	for (int i = 1; i <= 3; i++)
		feed(16, 200 - 20 * i, 100, true);
	for (int i = 0; i < 4; i++)
		feed(16, 140, 100, true);
	feed(16, 140, 100, false);
	CHECK(60 < far);
	ends(false, __LINE__);
	s_begin.take = false;
}

/* How far the page that slides in from the right is, in px: its image is where it is */
static int32_t come(void)
{
	lv_obj_t *img = lv_obj_get_child_by_type(lv_screen_active(), 1, &lv_image_class);

	CHECK(img != NULL);
	lv_obj_update_layout(lv_screen_active());
	return lv_display_get_horizontal_resolution(lv_display_get_default()) -
	       (img ? lv_obj_get_x(img) : 0);
}

/*
 * What comes late catches up with the finger, which goes on meanwhile, or rests: it is nearer with
 * each frame, never by a jump of most of the way, and under the finger to the px from
 * CONFIG_JANUS_GESTURE_CATCH_MS on. Where it goes is up to the finger, not to how far it has got
 */
static void check_caught(void)
{
	static const int32_t steps[] = { 0, 5, -3 };
	const int32_t start = 230, gone = 90;
	bool was = lv_obj_is_hidden(s_page[0]);

	s_begin.take = true;
	for (size_t i = 0; i < sizeof(steps) / sizeof(steps[0]); i++) {
		int32_t at = gone, before, first;
		uint32_t t0;

		s_begin.later = 2;
		feed(0, start, 100, true);
		feed(16, start - 30, 100, true);
		feed(16, start - 60, 100, true);
		CHECK(!tr_busy());
		feed(16, start - gone, 100, true);
		CHECK(tr_busy());
		t0 = osal_time_ms();
		first = before = at - come();
		/* A frame's part of the way, which the next frame shows */
		CHECK(first < gone && first > gone / 2);
		for (int k = 0; k < 25; k++) {
			int32_t behind;

			at += k < 15 ? steps[i] : 0;
			feed(8, start - at, 100, true);
			gui_step();
			behind = at - come();
			CHECK(behind >= 0 && behind <= before && before - behind <= gone / 2);
			before = behind;
			if (osal_time_ms() - t0 >= CONFIG_JANUS_GESTURE_CATCH_MS + FRAME)
				CHECK_EQ(behind, 0);
		}
		CHECK_EQ(before, 0);
		feed(200, start - at, 100, true);
		feed(16, start - at, 100, false);
		/* A third of the way, or not */
		ends(at * 100 > CONFIG_JANUS_GESTURE_COMMIT_PCT * 240, __LINE__);
	}
	/* The finger has gone far, and rests: all the way, though the page has hardly begun. And
	 * one that has gone back most of the way takes it back */
	for (int i = 0; i < 2; i++) {
		s_begin.later = 100;
		feed(0, start, 100, true);
		feed(16, start - 150, 100, true);
		feed(200, start - (i ? 30 : 150), 100, true);
		feed(200, start - (i ? 30 : 150), 100, true);
		s_begin.later = 0;
		feed(16, start - (i ? 30 : 150), 100, true);
		CHECK(tr_busy() && come() < (i ? 30 : 150) / 2);
		feed(1, start - (i ? 30 : 150), 100, false);
		ends(!i, __LINE__);
	}
	/* One that is there at once goes by as much as the finger, as ever */
	feed(0, start, 100, true);
	feed(16, start - 40, 100, true);
	CHECK_EQ(come(), 40);
	feed(16, start - 47, 100, true);
	CHECK_EQ(come(), 47);
	feed(400, start - 100, 100, true);
	CHECK_EQ(come(), 100);
	feed(200, start - 100, 100, false);
	ends(true, __LINE__);
	s_begin.take = false;
	/* The page the tests after it begin with is in front again */
	CHECK_EQ(lv_obj_is_hidden(s_page[0]), was);
}

/*
 * A drag that has nothing to follow the finger yet: the press is the gesture's all the same, the
 * receiver is asked again at each point, and what it has then goes after the finger
 */
static void check_later(void)
{
	int n = s_begin.n, clicks = s_got.clicks, reset = s_got.reset, done = s_got.done;

	s_begin.take = true;
	s_begin.later = 3;
	feed(0, 200, 100, true);
	for (int i = 1; i <= 3; i++) {
		feed(16, 200 - 20 * i, 100, true);
		CHECK_EQ(s_begin.n, n + i);
		CHECK_EQ(s_got.reset, reset + 1);
		CHECK(!tr_busy());
	}
	feed(16, 120, 100, true);
	CHECK_EQ(s_begin.n, n + 4);
	CHECK(tr_busy());
	CHECK(come() > 0 && come() < 40);
	feed(16, 90, 100, true);
	CHECK_EQ(s_begin.n, n + 4);
	/* The way made before counts for the flick */
	feed(16, 90, 100, false);
	ends(true, __LINE__);
	CHECK_EQ(s_got.done, done + 1);

	/* There only as the finger lets go: the flick sends it off, from where it is */
	s_begin.later = 3;
	n = s_begin.n;
	drag(200, 100, -90, 0, 3, 16);
	CHECK_EQ(s_begin.n, n + 4);
	ends(true, __LINE__);
	/* Not even then: it is kept, and goes off once the receiver says that it is there */
	s_begin.later = 5;
	n = s_begin.n;
	drag(200, 100, -90, 0, 3, 16);
	feed(16, 110, 100, false);
	CHECK_EQ(s_begin.n, n + 4);
	CHECK(!tr_busy());
	gesture_retry();
	CHECK_EQ(s_begin.n, n + 5);
	CHECK(!tr_busy());
	gesture_retry();
	CHECK_EQ(s_begin.n, n + 6);
	ends(true, __LINE__);
	gesture_retry();
	CHECK_EQ(s_begin.n, n + 6);
	/* Not for ever, nor past the next press, and not a drag that was to go back */
	for (int i = 0; i < 3; i++) {
		s_begin.later = 100;
		drag(200, 100, i == 2 ? -SLOP - 5 : -90, 0, 3, i == 2 ? 50 : 16);
		if (i == 0)
			osal_sleep_ms(500);
		if (i == 1) {
			feed(16, 200, 100, true);
			feed(16, 200, 100, false);
			clicks++;
		}
		n = s_begin.n;
		s_begin.later = 0;
		gesture_retry();
		CHECK_EQ(s_begin.n, n);
		CHECK(!tr_busy());
	}
	CHECK_EQ(s_got.clicks, clicks);
	s_begin.later = 0;
	/* The next press is LVGL's again */
	feed(0, 100, 100, true);
	feed(16, 100, 100, false);
	CHECK_EQ(s_got.clicks, clicks + 1);
	s_begin.take = false;
}

/*
 * Held still: asked about a hold once, at CONFIG_JANUS_GESTURE_HOLD_MS and not before, and not
 * at all once it is a drag. Taken, the press is the gesture's; not taken, it stays LVGL's and
 * may still become a drag. None of these drags is taken
 */
static void check_hold(void)
{
	int n = s_begin.n;
	int clicks = s_got.clicks;
	int reset = s_got.reset;
	uint32_t t0;

	s_begin.holds = 0;
	/* One ms short, then the time: asked once, from where it pressed */
	feed(0, 100, 120, true);
	feed(HOLD - 1, 100, 120, true);
	CHECK_EQ(s_begin.holds, 0);
	feed(1, 100, 120, true);
	CHECK_EQ(s_begin.holds, 1);
	CHECK_EQ(s_begin.hold.dir, GESTURE_HOLD);
	CHECK_EQ(s_begin.hold.edge, GESTURE_EDGE_NONE);
	CHECK_EQ(s_begin.hold.start.x, 100);
	CHECK_EQ(s_begin.hold.start.y, 120);
	/* Not taken: never asked again, and LVGL clicks it as it would any press */
	feed(HOLD, 100, 120, true);
	CHECK_EQ(s_begin.holds, 1);
	feed(20, 100, 120, false);
	CHECK_EQ(s_got.clicks, clicks + 1);
	CHECK_EQ(s_got.reset, reset);

	/* Moved a little, less than a drag, and held: a hold all the same */
	feed(0, 100, 120, true);
	feed(HOLD / 2, 100 + SLOP - 1, 120, true);
	feed(HOLD / 2, 100, 120, true);
	CHECK_EQ(s_begin.holds, 2);
	/* Not taken, it can still be a drag */
	feed(20, 100 + SLOP, 120, true);
	feed(20, 100 + SLOP, 120, false);
	CHECK_EQ(s_begin.n, n + 1);
	CHECK_EQ(s_begin.g.dir, GESTURE_RIGHT);

	/* A drag before the time: never a hold, however long it is held after */
	feed(0, 100, 120, true);
	feed(HOLD / 2, 100 - SLOP, 120, true);
	feed(HOLD, 100 - SLOP, 120, true);
	feed(20, 100 - SLOP, 120, false);
	CHECK_EQ(s_begin.n, n + 2);
	CHECK_EQ(s_begin.holds, 2);

	/*
	 * Points read late, in one read, each with the time it was made: one near where it
	 * pressed, then one far, made within the time. The first has the second behind it, so it
	 * counts at its own time, though the read is past the time: a drag, not a hold
	 */
	t0 = lv_tick_get();
	osal_sleep_ms(HOLD + 100);
	feed_at(t0, 100, 120, true);
	s_data.continue_reading = true;
	feed_at(t0 + 100, 102, 120, true);
	s_data.continue_reading = false;
	feed_at(t0 + 300, 100 + SLOP, 120, true);
	feed(20, 100 + SLOP, 120, false);
	CHECK_EQ(s_begin.holds, 2);
	CHECK_EQ(s_begin.n, n + 3);

	/* Taken: the press is the gesture's, so no click, no drag; LVGL let go of it */
	s_begin.take_hold = true;
	clicks = s_got.clicks;
	reset = s_got.reset;
	feed(0, 100, 120, true);
	feed(HOLD, 100, 120, true);
	CHECK_EQ(s_begin.holds, 3);
	CHECK_EQ(s_got.reset, reset + 1);
	CHECK(!lv_obj_has_state(s_page[0], LV_STATE_PRESSED));
	feed(20, 100 + 4 * SLOP, 120, true);
	feed(20, 100 + 4 * SLOP, 120, false);
	CHECK_EQ(s_got.clicks, clicks);
	CHECK_EQ(s_begin.n, n + 3);
	CHECK(!tr_busy());
	s_begin.take_hold = false;
}

/* The picture of the page coming in, where the layout has it: how far it is from its place */
static int32_t away(void)
{
	lv_obj_t *scr = lv_screen_active(), *img = NULL;

	for (uint32_t i = 0; i < lv_obj_get_child_count(scr); i++) {
		lv_obj_t *c = lv_obj_get_child(scr, (int32_t)i);

		if (lv_obj_check_type(c, &lv_image_class))
			img = c;
	}
	lv_obj_update_layout(scr);
	return img ? lv_obj_get_x(img) : -1;
}

/* Which of the two pages is in front, and the other */
static int front(void)
{
	return lv_obj_is_hidden(s_page[0]) ? 1 : 0;
}

/* A page follows the finger one to one before it is a drag, and a tap is a tap all the same */
static void check_trial(void)
{
	int32_t w = lv_display_get_horizontal_resolution(lv_display_get_default());
	int n = s_begin.n, trials = s_begin.trials, clicks = s_got.clicks, done = s_got.done;
	int reset = s_got.reset, was = front();
	const int far = CONFIG_JANUS_GESTURE_FOLLOW_PX;

	s_begin.take = s_begin.trial = true;
	/* Each pixel from the third on, there and back; asked for once */
	feed(0, 200, 100, true);
	feed(16, 200 - far + 1, 100, true);
	CHECK(!tr_busy());
	CHECK_EQ(s_begin.trials, trials);
	for (int i = far; i < SLOP; i++) {
		feed(16, 200 - i, 100, true);
		CHECK(tr_busy());
		CHECK_EQ(away(), w - i);
	}
	feed(16, 200 - far - 1, 100, true);
	CHECK_EQ(away(), w - far - 1);
	CHECK_EQ(s_begin.trials, trials + 1);
	CHECK_EQ(s_begin.n, n);
	/* The press is the page's still, and clicks it: it is in its place for that */
	CHECK_EQ(s_got.reset, reset);
	feed(16, 200 - far - 1, 100, false);
	CHECK_EQ(s_got.clicks, clicks + 1);
	CHECK_EQ(front(), was);
	CHECK(tr_for(s_page[was]) == NULL);
	CHECK_EQ(s_got.done, done + 1);
	CHECK(!s_got.completed);
	osal_sleep_ms(50);
	gui_step();
	CHECK(!tr_busy());

	/* On as a drag: the page does not jump, no one is asked again, and LVGL lets go of it */
	feed(0, 200, 100, true);
	feed(16, 200 - far, 100, true);
	feed(16, 200 - TAP, 100, true);
	CHECK_EQ(away(), w - TAP);
	CHECK_EQ(s_begin.n, n);
	CHECK_EQ(s_got.reset, reset + 1);
	feed(200, 200 - TAP, 100, true);
	feed(200, 200 - TAP, 100, false);
	ends(false, __LINE__);
	CHECK_EQ(s_got.clicks, clicks + 1);

	/* Another way in the end: back in its place, and the drag is another */
	feed(0, 200, 100, true);
	feed(16, 200 - far, 100, true);
	CHECK(tr_busy());
	s_begin.take = false;
	feed(16, 200 - far, 100 + SLOP + 1, true);
	CHECK_EQ(s_begin.n, n + 1);
	CHECK_EQ(s_begin.g.dir, GESTURE_DOWN);
	CHECK(tr_for(s_page[was]) == NULL && front() == was);
	feed(16, 200 - far, 100 + SLOP + 1, false);
	osal_sleep_ms(50);
	gui_step();
	CHECK(!tr_busy());
	s_begin.take = true;

	/* Not clearly one way: no trial, but a drag as before */
	n = s_begin.n;
	trials = s_begin.trials;
	feed(0, 200, 100, true);
	feed(16, 200 - far - 1, 100 - far, true);
	CHECK_EQ(s_begin.trials, trials);
	feed(16, 200 - 2 * SLOP, 100 - far, true);
	CHECK_EQ(s_begin.n, n + 1);
	CHECK(tr_busy());
	feed(200, 200 - 2 * SLOP, 100 - far, true);
	feed(200, 200 - 2 * SLOP, 100 - far, false);
	ends(false, __LINE__);

	/* A flick that is over before it is a drag by its points: the last one makes it one */
	was = front();
	feed(0, 200, 100, true);
	feed(16, 200 - SLOP + 1, 100, true);
	feed(16, 120, 100, false);
	ends(true, __LINE__);
	CHECK_EQ(front(), !was);

	/* Held still after a few px: a hold, with the page in its place */
	was = front();
	s_begin.take_hold = true;
	n = s_begin.holds;
	feed(0, 200, 100, true);
	feed(16, 200 - far, 100, true);
	CHECK(tr_busy());
	feed(HOLD, 200 - far, 100, true);
	CHECK_EQ(s_begin.holds, n + 1);
	CHECK(tr_for(s_page[was]) == NULL && front() == was);
	feed(16, 200 - far, 100, false);
	osal_sleep_ms(50);
	gui_step();
	CHECK(!tr_busy());
	s_begin.take_hold = false;
	s_begin.take = s_begin.trial = false;
}

/* A drag the way a widget goes along with the finger itself is that widget's: nobody else is asked,
 * neither for a try nor for the drag. The other way, and from an edge, it is as any */
static void check_followed(void)
{
	struct heard h;
	lv_obj_t *obj = widget(lv_obj_create(s_page[0]), &h);
	int n = s_begin.n, trials = s_begin.trials;

	lv_obj_set_scrollable(obj, false);
	gui_target_follows(obj, LV_DIR_HOR);
	s_begin.take = s_begin.trial = true;
	for (int way = -1; way <= 1; way += 2) {
		h = (struct heard){ 0 };
		feed(0, 120, 90, true);
		for (int i = 1; i <= 50; i++)
			feed(4, 120 + way * i, 90, true);
		/* Nor later, once it goes another way */
		feed(16, 120 + way * 50, 150, true);
		CHECK(!tr_busy());
		CHECK_EQ(h.pressing, 52);
		feed(16, 120 + way * 50, 150, false);
		CHECK_EQ(h.released, 1);
		CHECK_EQ(h.clicked, 0);
	}
	CHECK_EQ(s_begin.n, n);
	CHECK_EQ(s_begin.trials, trials);
	s_begin.take = s_begin.trial = false;
	/* Across it, or once it follows the finger no more */
	check_seen(120, 90, 0, 40, GESTURE_DOWN, GESTURE_EDGE_NONE);
	gui_target_follows(obj, LV_DIR_VER);
	check_seen(120, 90, 40, 0, GESTURE_RIGHT, GESTURE_EDGE_NONE);
	gui_target_follows(obj, LV_DIR_NONE);
	check_seen(120, 90, 0, 40, GESTURE_DOWN, GESTURE_EDGE_NONE);
	/* At the edge that brings a page back, that is what the finger is for */
	gui_target_follows(obj, LV_DIR_HOR);
	lv_obj_set_x(obj, 0);
	lv_obj_update_layout(lv_screen_active());
	s_begin.edge = true;
	check_seen(5, 90, 40, 0, GESTURE_RIGHT, GESTURE_EDGE_LEFT);
	s_begin.edge = false;
	lv_obj_delete(obj);
}

/*
 * A receiver may take a finger that was seen late only, farther in, and one that goes aside up to
 * twice as far, but nothing else: not one that goes more aside than that, nor the other way, nor
 * from farther in. Every other edge is as before
 */
static void check_reach(void)
{
	static const struct {
		int32_t x, dx, dy;
		bool slanted;
		enum gesture_dir dir;
		enum gesture_edge edge;
	} cases[] = {
		{ 100, 30, 0, true, GESTURE_RIGHT, GESTURE_EDGE_NONE },
		{ 100, 24, 42, true, GESTURE_RIGHT, GESTURE_EDGE_NONE },
		{ 100, 24, -42, true, GESTURE_RIGHT, GESTURE_EDGE_NONE },
		{ 5, 24, 42, true, GESTURE_RIGHT, GESTURE_EDGE_LEFT },
		{ 100, 18, 42, true, GESTURE_DOWN, GESTURE_EDGE_NONE },
		{ 100, 3, -42, true, GESTURE_UP, GESTURE_EDGE_NONE },
		{ 100, -38, 40, true, GESTURE_DOWN, GESTURE_EDGE_NONE },
		{ 100, -40, 10, true, GESTURE_LEFT, GESTURE_EDGE_NONE },
		{ 120, 24, 42, true, GESTURE_DOWN, GESTURE_EDGE_NONE },
		{ 100, 24, 42, false, GESTURE_DOWN, GESTURE_EDGE_NONE },
		{ 5, 24, 42, false, GESTURE_DOWN, GESTURE_EDGE_NONE },
	};

	s_begin.edge = true;
	s_begin.reach = 120;
	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		int near = s_begin.near;

		s_begin.slanted = cases[i].slanted;
		check_seen(cases[i].x, 100, cases[i].dx, cases[i].dy, cases[i].dir, cases[i].edge);
		CHECK_EQ(s_begin.near, near + (cases[i].x < 120));
		CHECK_EQ(s_begin.near, s_begin.gone);
		if (cases[i].dir == GESTURE_RIGHT)
			CHECK_EQ(s_begin.g.in, cases[i].x);
	}
	s_begin.edge = s_begin.slanted = false;
	s_begin.reach = 0;
}

/* A finger at the edge that a drag may begin at: the widget there hears of the press late, or
 * never. The device is read as the firmware's is, all the points there are at once */
static void check_edge(void)
{
	const uint32_t wait = CONFIG_JANUS_GESTURE_EDGE_WAIT_MS;
	int was = front(), clicks;
	struct heard h;
	lv_obj_t *obj;

	lv_indev_set_mode(s_indev, LV_INDEV_MODE_TIMER);
	lv_timer_pause(lv_indev_get_read_timer(s_indev));
	obj = widget(lv_button_create(s_page[was]), &h);
	lv_obj_set_pos(obj, 0, 60);
	lv_obj_update_layout(obj);
	s_begin.edge = true;

	/* A tap: the press and its end, as the finger lets go, where it went down */
	feed(0, 10, 90, true);
	feed(20, 11, 90, true);
	CHECK_EQ(h.pressing, 0);
	CHECK(!lv_obj_has_state(obj, LV_STATE_PRESSED));
	CHECK(gui_pressed());
	CHECK(gesture_busy());
	feed(20, 11, 90, false);
	CHECK_EQ(h.released, 1);
	CHECK_EQ(h.clicked, 3);
	CHECK(!gui_pressed());

	/* A finger that stays shows on the widget soon, and lets go of it as any */
	h = (struct heard){ 0 };
	feed(0, 10, 90, true);
	feed(wait - 1, 10, 90, true);
	CHECK(!lv_obj_has_state(obj, LV_STATE_PRESSED));
	feed(1, 10, 90, true);
	CHECK(lv_obj_has_state(obj, LV_STATE_PRESSED));
	feed(100, 10, 90, false);
	CHECK(h.clicked > 0);

	/* A drag nobody takes in the end is LVGL's from where the finger went down: one that
	 * scrolls the page scrolls it as far */
	h = (struct heard){ 0 };
	lv_obj_set_scrollable(s_page[was], true);
	lv_obj_set_height(obj, 500);
	lv_obj_update_layout(s_page[was]);
	feed(0, 10, 100, true);
	feed(16, 10, 100 - SLOP - 1, true);
	CHECK(!lv_obj_has_state(obj, LV_STATE_PRESSED));
	feed(16, 10, 60, true);
	CHECK(lv_obj_get_scroll_y(s_page[was]) > 0);
	feed(16, 10, 60, false);
	CHECK_EQ(h.clicked, 0);
	/* It goes on for a while by itself */
	for (int i = 0; i < 100; i++) {
		osal_sleep_ms(10);
		gui_step();
	}
	lv_obj_scroll_to_y(s_page[was], 0, LV_ANIM_OFF);
	lv_obj_set_scrollable(s_page[was], false);
	lv_obj_set_height(obj, 60);
	lv_obj_update_layout(s_page[was]);

	/* One that is taken the widget never hears of, on trial or not */
	h = (struct heard){ 0 };
	clicks = s_got.clicks;
	s_begin.take = true;
	for (int i = 0; i < 2; i++) {
		s_begin.trial = i;
		feed(0, 10, 90, true);
		for (int x = 14; x < 80; x += 4)
			feed(16, x, 90, true);
		CHECK(tr_busy());
		CHECK(gesture_busy());
		feed(200, 40, 90, true);
		feed(200, 40, 90, false);
		ends(false, __LINE__);
	}
	CHECK_EQ(h.pressing + h.released + h.clicked + h.reset, 0);
	CHECK_EQ(s_got.clicks, clicks);
	/* On trial for longer than the wait: nothing yet, and the tap in the end */
	feed(0, 10, 90, true);
	feed(16, 10 + CONFIG_JANUS_GESTURE_FOLLOW_PX, 90, true);
	feed(2 * wait, 10 + CONFIG_JANUS_GESTURE_FOLLOW_PX, 90, true);
	CHECK(tr_busy());
	CHECK_EQ(h.pressing, 0);
	feed(16, 10 + CONFIG_JANUS_GESTURE_FOLLOW_PX, 90, false);
	CHECK(h.clicked > 0);
	osal_sleep_ms(50);
	gui_step();
	CHECK(!tr_busy());

	/* Anywhere else, and where no drag from the edge is taken, it is told at once */
	h = (struct heard){ 0 };
	feed(0, EDGE, 90, true);
	CHECK(lv_obj_has_state(obj, LV_STATE_PRESSED));
	feed(16, EDGE, 90, false);
	s_begin.edge = false;
	feed(0, 10, 90, true);
	CHECK(lv_obj_has_state(obj, LV_STATE_PRESSED));
	/* The press goes, as a layer comes that it is not for */
	gesture_cancel_contact();
	feed(16, 10, 90, false);
	s_begin.edge = true;
	h = (struct heard){ 0 };
	feed(0, 10, 90, true);
	gesture_cancel_contact();
	feed(wait, 10, 90, true);
	feed(16, 10, 90, false);
	CHECK_EQ(h.pressing + h.released + h.clicked, 0);
	s_begin.edge = s_begin.take = s_begin.trial = false;
	lv_obj_delete(obj);
	lv_indev_set_mode(s_indev, LV_INDEV_MODE_EVENT);
}

/* A press at the edge that a drag may begin at is over once, for whoever may take that: as the
 * finger lets go, whatever it has done, as its hold is taken, or as the press is ended. A drag let
 * go of that still waits for its page is over after that */
static void check_gone(void)
{
	s_begin.edge = true;
	s_begin.near = s_begin.gone = 0;
	/* A tap, a finger that rests, one that goes along the edge, and one that is not there */
	feed(0, 10, 90, true);
	CHECK(s_begin.near == 1 && s_begin.gone == 0);
	feed(20, 10, 90, false);
	CHECK_EQ(s_begin.gone, 1);
	feed(0, 10, 90, true);
	feed(HOLD + 20, 10, 90, true);
	CHECK_EQ(s_begin.gone, 1);
	feed(20, 10, 90, false);
	CHECK_EQ(s_begin.gone, 2);
	feed(0, 10, 90, true);
	feed(20, 10, 150, true);
	CHECK_EQ(s_begin.gone, 2);
	feed(20, 10, 150, false);
	CHECK_EQ(s_begin.gone, 3);
	feed(0, EDGE, 90, true);
	feed(20, EDGE, 90, false);
	CHECK(s_begin.near == 3 && s_begin.gone == 3);
	/* The hold is taken, and the press ended: not again as the finger lets go */
	s_begin.take_hold = true;
	feed(0, 10, 90, true);
	feed(HOLD, 10, 90, true);
	CHECK_EQ(s_begin.gone, 4);
	feed(20, 10, 90, false);
	CHECK_EQ(s_begin.gone, 4);
	s_begin.take_hold = false;
	feed(0, 10, 90, true);
	gesture_cancel_contact();
	CHECK_EQ(s_begin.gone, 5);
	feed(20, 10, 90, false);
	CHECK_EQ(s_begin.gone, 5);
	/* Drags that are taken: one with its page, let go of, and one without, that gets it later,
	 * too late, or never, as the next finger is there */
	s_begin.take = true;
	for (int i = 0; i < 4; i++) {
		int before = s_begin.gone;

		s_begin.later = i ? 100 : 0;
		feed(0, 10, 90, true);
		for (int x = 40; x <= 200; x += 40)
			feed(16, x, 90, true);
		CHECK_EQ(s_begin.gone, before);
		feed(16, 200, 90, false);
		CHECK_EQ(s_begin.gone, before + !i);
		s_begin.later = 0;
		if (i == 2)
			osal_sleep_ms(600);
		if (i == 3) {
			feed(0, 100, 90, true);
			CHECK_EQ(s_begin.gone, before + 1);
			feed(16, 100, 90, false);
		}
		gesture_retry();
		CHECK_EQ(s_begin.gone, before + 1);
		CHECK_EQ(tr_busy(), i < 2);
		tr_finish_all();
	}
	/* One that is to go back has no use for it any more */
	s_begin.later = 100;
	feed(0, 10, 90, true);
	feed(16, 40, 90, true);
	feed(400, 40, 90, true);
	feed(16, 40, 90, false);
	CHECK_EQ(s_begin.gone, s_begin.near);
	s_begin.later = 0;
	s_begin.edge = s_begin.take = false;
}

/* A page's slide or a list's motion, to its end */
static void rest(void)
{
	for (int i = 0; i < 100; i++) {
		osal_sleep_ms(10);
		gui_step();
	}
}

/*
 * A finger that rolls by more than a drag needs and less than a tap may: what has begun to follow
 * it goes back, or stays, and what it pressed is tapped, once
 */
static void check_wobble(void)
{
	int page = lv_obj_is_hidden(s_page[0]) ? 1 : 0;
	struct heard h, near;
	lv_obj_t *obj, *row, *cover;
	int32_t was;

	/* As the watch's panel is read: all there is at once */
	lv_indev_set_mode(s_indev, LV_INDEV_MODE_TIMER);

	/* A page that follows, on trial or not, one that ignores the drag, and no page yet */
	obj = widget(lv_switch_create(s_page[page]), &h);
	for (int i = 0; i < 4; i++) {
		s_begin.take = i < 2 || i == 3;
		s_begin.trial = i == 1;
		s_begin.nothing = i == 2;
		s_begin.later = i == 3 ? 100 : 0;
		h = (struct heard){ 0 };
		drag(90, 90, TAP - 1, 0, 3, 16);
		CHECK(!lv_obj_is_hidden(s_page[page]) && tr_for(s_page[page]) == NULL);
		CHECK_EQ(h.clicked, 3);
		CHECK_EQ(h.changed, 1);
		CHECK(!lv_obj_has_state(obj, LV_STATE_PRESSED));
		rest();
		CHECK(!tr_busy() && !s_got.completed);
		/* Any farther, or for longer, and it is the page's alone */
		h = (struct heard){ 0 };
		drag(90, 90, TAP, 0, 3, 16);
		rest();
		drag(90, 90, TAP - 1, 0, 2, HOLD / 2);
		rest();
		CHECK_EQ(h.clicked + h.changed, 0);
	}
	s_begin.nothing = false;
	s_begin.later = 0;
	/* One that waits at the edge hears of it once */
	s_begin.take = s_begin.edge = true;
	lv_obj_set_x(obj, 0);
	lv_obj_update_layout(s_page[page]);
	h = (struct heard){ 0 };
	drag(5, 90, TAP - 1, 0, 3, 16);
	CHECK_EQ(h.pressed, 1);
	CHECK_EQ(h.clicked, 3);
	CHECK_EQ(h.changed, 1);
	rest();
	s_begin.take = s_begin.edge = false;
	lv_obj_delete(obj);

	/* A list, and a row that moves with it */
	obj = lv_obj_create(s_page[page]);
	lv_obj_remove_style_all(obj);
	lv_obj_set_size(obj, 200, 150);
	row = widget(lv_switch_create(obj), &h);
	cover = widget(lv_obj_create(obj), &near);
	lv_obj_set_y(cover, 125);
	lv_obj_set_height(cover, 300);
	lv_obj_update_layout(obj);
	drag(90, 100, 0, -(TAP - 1), 3, 16);
	CHECK_EQ(h.clicked, 3);
	CHECK_EQ(h.changed, 1);
	CHECK_EQ(near.clicked, 0);
	/* It has followed the finger, and rests there: nothing throws it */
	was = lv_obj_get_scroll_y(obj);
	CHECK(was > 0 && was < TAP);
	rest();
	CHECK_EQ(lv_obj_get_scroll_y(obj), was);
	/* Beyond its start, and back by itself */
	lv_obj_scroll_to_y(obj, 0, LV_ANIM_OFF);
	h = (struct heard){ 0 };
	drag(90, 90, 0, TAP - 1, 3, 16);
	CHECK_EQ(h.clicked, 3);
	rest();
	CHECK_EQ(lv_obj_get_scroll_y(obj), 0);
	/* Farther, or slower, it scrolls */
	h = (struct heard){ 0 };
	drag(90, 100, 0, -TAP, 3, 16);
	rest();
	drag(90, 100, 0, -(TAP - 1), 2, HOLD / 2);
	rest();
	CHECK_EQ(h.clicked + h.changed, 0);
	CHECK(lv_obj_get_scroll_y(obj) > 0);
	lv_obj_scroll_to_y(obj, 0, LV_ANIM_OFF);
	/* Covered meanwhile, taken away by another layer, or gone: nothing is tapped */
	h = (struct heard){ 0 };
	near = (struct heard){ 0 };
	feed(0, 90, 100, true);
	feed(16, 90, 100 - TAP + 1, true);
	lv_obj_move_foreground(cover);
	lv_obj_set_y(cover, 0);
	lv_obj_update_layout(obj);
	feed(16, 90, 100 - TAP + 1, false);
	CHECK_EQ(h.clicked + near.clicked, 0);
	lv_obj_delete(cover);
	feed(0, 90, 100, true);
	feed(16, 90, 100 - TAP + 1, true);
	gesture_cancel_contact();
	CHECK(!gesture_taps());
	feed(16, 90, 100 - TAP + 1, false);
	CHECK_EQ(h.clicked + h.changed, 0);
	feed(0, 90, 100, true);
	feed(16, 90, 100 - TAP + 1, true);
	lv_obj_delete(row);
	feed(16, 90, 100 - TAP + 1, false);
	rest();
	lv_obj_delete(obj);
	lv_indev_set_mode(s_indev, LV_INDEV_MODE_EVENT);
}

/* A tap at (x, y); and whether it was one on the widget alone that is told of */
static bool taps(int32_t x, int32_t y, struct heard *h)
{
	*h = (struct heard){ 0 };
	feed(16, x, y, true);
	feed(16, x, y, false);
	return h->clicked > 0;
}

/* A press beside a target is told as one on the nearest, and so are the points that follow */
static void check_target(void)
{
	lv_obj_t *page = s_page[lv_obj_is_hidden(s_page[0])], *ground, *a, *b, *other;
	struct heard ha, hb, ho;
	lv_point_t at;

	lv_indev_set_mode(s_indev, LV_INDEV_MODE_TIMER);
	ground = lv_obj_create(page);
	lv_obj_remove_style_all(ground);
	lv_obj_set_size(ground, 240, 200);
	/* a at (60, 60), 120 by 60, and b 11 px below it: the point in the middle is as near to
	 * both */
	a = widget(lv_obj_create(ground), &ha);
	b = widget(lv_obj_create(ground), &hb);
	lv_obj_set_y(b, 131);
	lv_obj_update_layout(page);
	/* Nobody has said what they are */
	CHECK(!taps(60 - 1, 90, &ha));
	gui_target_set(ground, false);
	gui_target_set(a, true);
	gui_target_set(b, true);
	CHECK(gui_target_is(a) && !gui_target_is(ground));
	/* Straight across, and both ways at once, up to the last px */
	CHECK(taps(60 - REACH, 90, &ha));
	CHECK(!taps(60 - REACH - 1, 90, &ha));
	CHECK(taps(60 - REACH, 60 - REACH, &ha));
	CHECK(taps(179 + REACH, 60 - REACH, &ha));
	CHECK(!taps(179 + REACH, 60 - REACH - 1, &ha));
	/* Between the two the nearer one, and on one its own however near the other is */
	CHECK(taps(100, 124, &ha) && !hb.clicked);
	CHECK(taps(100, 126, &hb));
	CHECK(taps(100, 119, &ha));
	CHECK(taps(100, 131, &hb));
	/* The points that follow are as far away from the finger's, but on the display */
	feed(16, 40, 90, true);
	CHECK(lv_obj_has_state(a, LV_STATE_PRESSED));
	lv_indev_get_point(s_indev, &at);
	CHECK(at.x == 60 && at.y == 90);
	feed(16, 45, 95, true);
	lv_indev_get_point(s_indev, &at);
	CHECK(at.x == 65 && at.y == 95);
	CHECK(gesture_down() && !gesture_moved());
	feed(16, lv_display_get_horizontal_resolution(NULL) - 1, 95, true);
	lv_indev_get_point(s_indev, &at);
	CHECK_EQ(at.x, lv_display_get_horizontal_resolution(NULL) - 1);
	feed(16, 45, 95, false);
	/* The next press is where it is */
	feed(16, 70, 90, true);
	lv_indev_get_point(s_indev, &at);
	CHECK(at.x == 70 && at.y == 90);
	feed(16, 70, 90, false);
	/* One that rolls beside it taps it as well */
	lv_obj_set_scrollable(ground, true);
	ha = (struct heard){ 0 };
	drag(50, 90, 0, TAP - 1, 2, 16);
	CHECK_EQ(ha.clicked, 3);
	rest();
	lv_obj_scroll_to(ground, 0, 0, LV_ANIM_OFF);

	/* What is something else keeps its press, and one nearer to it; what is off, hidden or
	 * covered gets none */
	other = widget(lv_obj_create(ground), &ho);
	lv_obj_set_pos(other, 0, 60);
	lv_obj_set_size(other, 50, 60);
	lv_obj_update_layout(page);
	CHECK(taps(49, 90, &ho));
	CHECK(!taps(54, 90, &ha));
	CHECK(taps(55, 90, &ha));
	lv_obj_set_x(other, 30);
	lv_obj_update_layout(page);
	lv_obj_set_width(other, 40);
	lv_obj_update_layout(page);
	/* Its nearest point is under the other one: nothing there */
	CHECK(!taps(25, 90, &ha));
	lv_obj_delete(other);
	lv_obj_add_state(a, LV_STATE_DISABLED);
	CHECK(!taps(50, 90, &ha));
	lv_obj_remove_state(a, LV_STATE_DISABLED);
	lv_obj_set_hidden(a, true);
	CHECK(!taps(50, 90, &ha));
	lv_obj_set_hidden(a, false);
	/* Of one cut off by its parent the part that shows */
	lv_obj_set_height(ground, 90);
	lv_obj_update_layout(page);
	gui_target_set(page, false);
	CHECK(taps(100, 89 + REACH, &ha));
	CHECK(!taps(100, 89 + REACH + 1, &ha));

	/* One as large as the display is ground for the others on it, and has the rest */
	gui_target_set(page, true);
	CHECK(taps(100, 89 + REACH, &ha));
	ha = (struct heard){ 0 };
	{
		int clicks = s_got.clicks;

		CHECK(!taps(100, 89 + REACH + 1, &ha));
		CHECK_EQ(s_got.clicks, clicks + 1);
	}
	lv_obj_delete(ground);
	lv_obj_set_user_flag(page, 0, false);
	lv_indev_set_mode(s_indev, LV_INDEV_MODE_EVENT);
}

/* A box of its own color at a place, ground as the page loader has one that takes no taps */
static lv_obj_t *box(lv_obj_t *parent, int32_t x, int32_t y, int32_t w, int32_t h)
{
	lv_obj_t *obj = lv_obj_create(parent);

	lv_obj_remove_style_all(obj);
	lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
	lv_obj_set_pos(obj, x, y);
	lv_obj_set_size(obj, w, h);
	gui_target_set(obj, false);
	lv_obj_update_layout(obj);
	return obj;
}

static lv_obj_t *text(lv_obj_t *parent, const char *what, int32_t x, int32_t y)
{
	lv_obj_t *label = lv_label_create(parent);

	lv_label_set_text(label, what);
	lv_obj_set_pos(label, x, y);
	lv_obj_update_layout(label);
	return label;
}

/* What shows and is no target keeps a press on it, or nearer to it than to the target */
static void check_kept(void)
{
	lv_obj_t *page = s_page[lv_obj_is_hidden(s_page[0])], *ground, *title, *under, *a, *obj;
	struct heard h;

	lv_indev_set_mode(s_indev, LV_INDEV_MODE_TIMER);
	ground = lv_obj_create(page);
	lv_obj_remove_style_all(ground);
	lv_obj_set_size(ground, 240, 240);
	gui_target_set(ground, false);
	/* The title ends 20 px above the target, which is at (60, 60), 120 by 60: at 39 */
	title = text(ground, "Title", 60, 0);
	lv_obj_set_y(title, 40 - lv_obj_get_height(title));
	under = box(ground, 30, 0, 200, 200);
	lv_obj_set_hidden(under, true);
	a = widget(lv_obj_create(ground), &h);
	gui_target_set(a, true);
	CHECK(!taps(70, 39, &h));
	CHECK(!taps(70, 49, &h));
	CHECK(taps(70, 50, &h));
	CHECK(taps(70, 60, &h));
	/* However close it stands above the target */
	lv_obj_set_y(title, 56 - lv_obj_get_height(title));
	lv_obj_update_layout(title);
	CHECK(!taps(70, 55, &h));
	CHECK(taps(70, 58, &h));
	lv_obj_set_y(title, 40 - lv_obj_get_height(title));

	/* The text does, and not the room beside it */
	lv_obj_set_width(title, 120);
	lv_obj_update_layout(title);
	CHECK(!taps(70, 45, &h));
	CHECK(taps(120, 45, &h) && taps(170, 45, &h));
	lv_obj_set_style_text_align(title, LV_TEXT_ALIGN_CENTER, 0);
	CHECK(!taps(120, 45, &h));
	CHECK(taps(70, 45, &h) && taps(170, 45, &h));
	lv_obj_set_style_text_align(title, LV_TEXT_ALIGN_RIGHT, 0);
	CHECK(!taps(170, 45, &h));
	CHECK(taps(70, 45, &h) && taps(120, 45, &h));

	/* Nor what does not show: hidden, transparent, without a text, or under something else */
	lv_obj_set_hidden(title, true);
	CHECK(taps(170, 45, &h));
	lv_obj_set_hidden(title, false);
	lv_obj_set_style_opa(title, LV_OPA_TRANSP, 0);
	CHECK(taps(170, 45, &h));
	lv_obj_set_style_opa(title, LV_OPA_COVER, 0);
	CHECK(!taps(170, 45, &h));
	lv_obj_set_hidden(under, false);
	CHECK(taps(170, 45, &h));
	/* What the target lies on is its ground */
	CHECK(taps(40, 90, &h));
	lv_obj_set_hidden(under, true);
	lv_label_set_text(title, "");
	lv_obj_update_layout(title);
	CHECK(taps(170, 45, &h));
	lv_obj_delete(title);

	/* A sign close beside or below the target is its own, and one farther off is not */
	obj = text(ground, ":", 183, 80);
	CHECK(taps(184, 85, &h));
	lv_obj_set_x(obj, 179 + REACH);
	lv_obj_update_layout(obj);
	CHECK(!taps(179 + REACH, 85, &h));
	CHECK(taps(179 + REACH / 2, 85, &h));
	lv_obj_delete(obj);
	CHECK(taps(179 + REACH, 85, &h));
	obj = text(ground, "Name", 100, 122);
	CHECK(taps(105, 125, &h));
	lv_obj_delete(obj);

	/* A box with something of its own to see, such as an entry that takes no taps */
	obj = box(ground, 60, 130, 120, 60);
	CHECK(!taps(100, 132, &h));
	CHECK(!taps(100, 125, &h));
	CHECK(taps(100, 124, &h));
	lv_obj_set_style_bg_opa(obj, LV_OPA_TRANSP, 0);
	CHECK(taps(100, 132, &h));
	lv_obj_delete(ground);
	lv_indev_set_mode(s_indev, LV_INDEV_MODE_EVENT);
}

/*
 * A contact that lies still is no use after a while, and is one again once it moves on; its press
 * goes on, whoever has it. The points are given the times they are to have been made at
 */
static void check_rest(void)
{
	const uint32_t rest = CONFIG_JANUS_GESTURE_REST_MS;
	int clicks = s_got.clicks;

	s_begin.take_hold = false;
	CHECK(!gesture_busy());
	feed_at(lv_tick_get() - rest + 200, 100, 100, true);
	CHECK(gesture_busy());
	osal_sleep_ms(210);
	CHECK(!gesture_busy());
	/* It wobbles by less than a drag */
	feed(0, 100 + SLOP - 1, 100, true);
	feed(0, 100, 100, true);
	CHECK(!gesture_busy());
	CHECK(gesture_down() && lv_indev_get_state(s_indev) == LV_INDEV_STATE_PRESSED);
	/* On from where it lay, it is a finger again */
	feed(0, 100, 100 + SLOP, true);
	CHECK(gesture_busy());
	feed(0, 100, 100, false);
	CHECK(!gesture_busy());
	CHECK_EQ(s_got.clicks, clicks);
	/* Moving all the time, for a minute at most */
	for (int left = -1; left <= 1; left += 2) {
		uint32_t began = lv_tick_get() - 60000 + left * 500;

		feed_at(began, 100, 100, true);
		for (int i = 1; i < 60; i++)
			feed_at(began + i * 1000, 100, i & 1 ? 100 + 2 * SLOP : 100, true);
		CHECK_EQ(gesture_busy(), left > 0);
		feed(0, 100, 100, false);
	}
	CHECK_EQ(s_got.clicks, clicks);
	/* A press that has rested still taps, as LVGL has it */
	feed_at(lv_tick_get() - 2 * rest, 100, 100, true);
	CHECK(!gesture_busy());
	feed(20, 100, 100, false);
	CHECK_EQ(s_got.clicks, clicks + 1);
}

/* The press ends with the light; what is there as it comes back is nobody's until it lifts */
static void check_light(void)
{
	int clicks = s_got.clicks, holds = s_begin.holds, asked = s_begin.n, reset = s_got.reset;

	s_begin.take = s_begin.take_hold = true;
	/* A finger on a widget, through the dark and beyond */
	feed(0, 100, 100, true);
	gesture_screen(false);
	CHECK_EQ(s_got.reset, reset + 1);
	CHECK(!gesture_busy());
	feed(20, 100, 100, true);
	gesture_screen(true);
	feed(HOLD + 20, 100, 100, true);
	feed(20, 100 + 4 * SLOP, 100, true);
	CHECK(!gesture_busy() && gesture_down());
	feed(20, 100 + 4 * SLOP, 100, false);
	/* One that came in the dark, read then or only after */
	for (int i = 0; i < 2; i++) {
		uint32_t t;

		gesture_screen(false);
		osal_sleep_ms(5);
		t = osal_time_ms();
		if (i == 0)
			feed(0, 100, 100, true);
		osal_sleep_ms(5);
		gesture_screen(true);
		if (i == 1)
			feed_at(t, 100, 100, true);
		CHECK(gesture_down() && !gesture_busy());
		CHECK(lv_indev_get_state(s_indev) == LV_INDEV_STATE_RELEASED);
		feed(HOLD + 20, 100, 100, true);
		feed(20, 100, 100 + 4 * SLOP, true);
		feed(20, 100, 100, false);
	}
	CHECK_EQ(s_got.clicks, clicks);
	CHECK_EQ(s_begin.holds, holds);
	CHECK_EQ(s_begin.n, asked);
	CHECK(!tr_busy());
	/* It has lifted: the next one is held, or taps */
	feed(0, 100, 100, true);
	CHECK(gesture_busy());
	feed(HOLD + 20, 100, 100, true);
	CHECK_EQ(s_begin.holds, holds + 1);
	feed(20, 100, 100, false);
	/* A drag goes back as the light goes */
	feed(0, 100, 100, true);
	feed(20, 100 - 4 * SLOP, 100, true);
	CHECK(tr_busy());
	gesture_screen(false);
	CHECK(!tr_busy());
	CHECK(!s_got.completed);
	gesture_screen(true);
	feed(20, 100, 100, false);
	/* Lit twice is as lit once: the time of the light is the first one's */
	feed(0, 100, 100, true);
	gesture_screen(true);
	CHECK(gesture_busy());
	s_begin.take = s_begin.take_hold = false;
	feed(20, 100, 100, false);
	CHECK_EQ(s_got.clicks, clicks + 1);
}

void test_gesture(void)
{
	/* No pointer yet: no drags, and the receiver is not kept, so it can be given again */
	CHECK_EQ(gesture_init(begin), 1);
	s_indev = lv_indev_create();
	lv_indev_set_type(s_indev, LV_INDEV_TYPE_POINTER);
	lv_indev_set_read_cb(s_indev, read_cb);
	lv_indev_set_mode(s_indev, LV_INDEV_MODE_EVENT);
	s_page[0] = page();
	s_page[1] = page();
	lv_obj_set_hidden(s_page[1], true);
	lv_obj_update_layout(lv_screen_active());

	CHECK_EQ(gesture_init(NULL), -1);
	CHECK_EQ(gesture_init(begin), 0);
	CHECK_EQ(gesture_init(begin), -1);

	check_lvgl();
	check_far();
	check_taken();
	check_flick();
	check_later();
	check_caught();
	check_hold();
	check_trial();
	check_followed();
	check_edge();
	check_gone();
	check_reach();
	check_wobble();
	check_target();
	check_kept();
	check_rest();
	check_light();

	lv_indev_delete(s_indev);
	lv_obj_delete(s_page[0]);
	lv_obj_delete(s_page[1]);
}
