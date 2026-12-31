// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * wm tests: a visit (wm/navigation/visit.c), to the tests' own system surface from the root's page,
 * which is the tests' system page. It slides in once it is started, and is left by the
 * crown and by a finger from the left edge, from a page of its own over it too, and whatever comes
 * in between: another finger, the menu, a surface that will not start. Then the signs over the face
 * (wm/face/signs.c), which ask for one: what they show, what they cost, and a finger on one that
 * taps, swipes, or is taken away.
 */
#include "harness.h"

#include "datacenter/datacenter.h"
#include "datacenter/topics/phone.h"
#include "face/signs.h"
#include "gui/gui.h"
#include "gui/honeycomb.h"
#include "gui/motion.h"
#include "gui/still.h"
#include "gui/transition.h"
#include "wm/app_manager.h"
#include "wm/input.h"
#include "wm/launcher.h"
#include "wm/layer.h"
#include "wm/navigation.h"
#include "wm/page_manager.h"
#include "wm/root.h"

#include <string.h>

#define NAME	 "tsurface"
#define SLIDE_MS (CONFIG_JANUS_TR_SLIDE_MS + LV_DEF_REFR_PERIOD + 20)

static const struct wm_input s_press = { .kind = WM_INPUT_CROWN_PRESS };

static bool on_top(const char *name)
{
	const struct layer *top = layer_top();

	return top && !strcmp(top->name, name);
}

static lv_obj_t *base(void)
{
	return root_host(root_index());
}

/* At rest with nothing of a visit left, after so many of them */
static void at_root(int enters, unsigned int line)
{
	if (!on_top("root") || nav_busy() || tr_busy() || lv_obj_is_hidden(base()) ||
	    am_foreground() != NULL || pm_depth() != 0 || test_surface_enters != enters ||
	    test_surface_leaves != enters) {
		printf("  FAIL %s:%u: top %s, busy %d, slide %d, hidden %d, %d enters, %d leaves\n",
		       __FILE__, line, layer_top() ? layer_top()->name : "none", nav_busy(),
		       tr_busy(), lv_obj_is_hidden(base()), test_surface_enters,
		       test_surface_leaves);
		test_failures++;
	}
}

/* At the destination, which is what is seen */
static void visiting(int enters, unsigned int line)
{
	const struct am_app *there = am_foreground();

	if (!on_top("visited") || tr_busy() || !lv_obj_is_hidden(base()) || there == NULL ||
	    strcmp(am_desc(there)->name, NAME) || test_surface_enters != enters ||
	    test_surface_leaves != enters - 1) {
		printf("  FAIL %s:%u: top %s, slide %d, hidden %d, %d enters, %d leaves\n",
		       __FILE__, line, layer_top() ? layer_top()->name : "none", tr_busy(),
		       lv_obj_is_hidden(base()), test_surface_enters, test_surface_leaves);
		test_failures++;
	}
}

/* How often LVGL is told to draw something again as the destination starts, of which nothing is to
 * be seen before the slide */
static unsigned int s_told;

static void told(lv_event_t *e)
{
	(void)e;
	s_told += nav_busy() && !tr_busy() && test_surface_enters > test_surface_leaves;
}

/* Until its slide has begun. It has been started by then */
static void until_slide(int enters)
{
	lv_display_t *display = lv_display_get_default();

	s_told = 0;
	lv_display_add_event_cb(display, told, LV_EVENT_INVALIDATE_AREA, NULL);
	for (int i = 0; i < 400 && !tr_busy(); i++)
		run_for(5);
	lv_display_remove_event_cb_with_user_data(display, told, NULL);
	CHECK(tr_busy());
	CHECK_EQ(s_told, 0);
	CHECK_EQ(test_surface_enters, enters);
}

static void visit(int enters)
{
	CHECK_EQ(nav_visit(NAME), 0);
	until_slide(enters);
	run_for(SLIDE_MS);
	visiting(enters, __LINE__);
}

static int by_function(int enters)
{
	/* No such destination, and none twice */
	CHECK_EQ(nav_visit("nowhere"), -1);
	at_root(enters, __LINE__);

	visit(++enters);
	CHECK_EQ(nav_visit(NAME), -1);
	visiting(enters, __LINE__);
	CHECK(wm_input(&s_press));
	/* It slides back over what was left, and is there until then */
	CHECK(tr_busy() && on_top("visited"));
	run_for(SLIDE_MS);
	at_root(enters, __LINE__);

	/* From a page over its own, by one press */
	visit(++enters);
	test_open(NAME, "open", 1);
	CHECK(wm_input(&s_press));
	run_for(SLIDE_MS);
	at_root(enters, __LINE__);

	/* A finger from the edge: one that turns round stays */
	visit(++enters);
	swipe(2, 120, 60, 0, 6, 16, true);
	CHECK(tr_busy());
	for (int i = 0; i < 6; i++)
		finger(16, 62 - 10 * i, 120, true);
	finger(16, 2, 120, false);
	run_for(SLIDE_MS);
	visiting(enters, __LINE__);
	swipe(2, 120, 200, 0, 10, 16, false);
	run_for(SLIDE_MS);
	at_root(enters, __LINE__);
	return enters;
}

/* Something that covers the screen opens an application behind it, from the menu: the visit is
 * over, also in the middle of its slide, and the crown goes back through the menu */
static int behind(int enters)
{
	for (int moving = 0; moving < 2; moving++) {
		int rc = 0;

		CHECK_EQ(nav_visit(NAME), 0);
		until_slide(++enters);
		run_for(moving ? 60 : SLIDE_MS);
		if (moving)
			tr_finish_all();
		for (int i = 0; i < 400 && (rc = nav_menu_launch("hello1")) == 0; i++)
			run_for(5);
		CHECK_EQ(rc, 1);
		CHECK_EQ(test_surface_leaves, enters);
		CHECK(on_top("launched"));
		CHECK(am_foreground() && !strcmp(am_desc(am_foreground())->name, "hello1"));
		for (int press = 0; press < 2; press++) {
			CHECK(wm_input(&s_press));
			for (int i = 0; i < 400 && launcher_animating(); i++)
				run_for(5);
			run_for(100);
		}
		at_root(enters, __LINE__);
	}
	return enters;
}

/* The crown at every point of the way in, and what else can come between */
static int in_between(int enters)
{
	/* Before it has started, the press is the root's: the menu takes the place */
	CHECK_EQ(nav_visit(NAME), 0);
	CHECK(wm_input(&s_press));
	for (int i = 0; i < 400 && launcher_animating(); i++)
		run_for(5);
	CHECK(on_top("launcher"));
	CHECK(!nav_busy());
	CHECK_EQ(test_surface_enters, enters);
	/* The menu does not go away for one either */
	CHECK_EQ(nav_visit(NAME), -1);
	CHECK(wm_input(&s_press));
	for (int i = 0; i < 400 && launcher_animating(); i++)
		run_for(5);
	run_for(100);
	at_root(enters, __LINE__);

	/* In the middle of the slide */
	CHECK_EQ(nav_visit(NAME), 0);
	until_slide(++enters);
	run_for(60);
	CHECK(wm_input(&s_press));
	run_for(SLIDE_MS);
	at_root(enters, __LINE__);

	/* It will not start */
	test_surface_answer = -1;
	CHECK_EQ(nav_visit(NAME), 0);
	enters++;
	run_for(200);
	test_surface_answer = 0;
	CHECK_EQ(test_surface_enters, enters);
	/* It was never in front, so there was nothing to leave */
	test_surface_leaves++;
	at_root(enters, __LINE__);

	enters = behind(enters);

	/* The strip is swiped as it is asked for: the page of the finger is what counts */
	nav_visit_expect(NAME);
	run_for(100);
	CHECK(nav_busy());
	nav_visit_expect(NULL);
	at_root(enters, __LINE__);
	return enters;
}

/* Something that moves, how often it did, and how often without a slide */
static struct gui_motion s_motion;
static unsigned int s_moves, s_before;

static void moves(void *owner, int32_t now, bool final)
{
	(void)owner;
	(void)now;
	(void) final;
	s_moves++;
	s_before += !tr_busy();
}

static void goes_on(unsigned int line)
{
	s_moves = 0;
	run_for(100);
	if (!s_moves) {
		printf("  FAIL %s:%u: what moved stands still\n", __FILE__, line);
		test_failures++;
	}
}

/* From the tap to its slide nothing moves, so that no step waits for a frame. It goes on whatever
 * comes of the visit */
static int without_motion(int enters)
{
	CHECK(gui_motion_run(&s_motion, moves, NULL));
	nav_visit_expect(NAME);
	/* Nobody has asked for more than the page yet */
	goes_on(__LINE__);
	s_before = 0;
	CHECK_EQ(nav_visit(NAME), 0);
	until_slide(++enters);
	CHECK_EQ(s_before, 0);
	goes_on(__LINE__);
	run_for(SLIDE_MS);
	visiting(enters, __LINE__);
	CHECK(wm_input(&s_press));
	run_for(SLIDE_MS);
	at_root(enters, __LINE__);

	/* Something else takes the screen before the slide */
	CHECK_EQ(nav_visit(NAME), 0);
	CHECK(wm_input(&s_press));
	goes_on(__LINE__);
	for (int i = 0; i < 400 && launcher_animating(); i++)
		run_for(5);
	CHECK(wm_input(&s_press));
	for (int i = 0; i < 400 && launcher_animating(); i++)
		run_for(5);
	run_for(100);
	at_root(enters, __LINE__);

	/* It will not start */
	test_surface_answer = -1;
	CHECK_EQ(nav_visit(NAME), 0);
	enters++;
	run_for(200);
	test_surface_answer = 0;
	CHECK_EQ(test_surface_enters, enters);
	test_surface_leaves++;
	goes_on(__LINE__);
	at_root(enters, __LINE__);
	gui_motion_stop(&s_motion);
	return enters;
}

/* ---------------------------------------------------------------- the signs */

/* A sign asks for the player, and the tests have their surface in its place */
static struct {
	unsigned int expects, gone, opens;
} s_asked;

static void expect(const char *name)
{
	if (name != NULL) {
		CHECK(!strcmp(name, "music"));
		s_asked.expects++;
	} else {
		s_asked.gone++;
	}
	nav_visit_expect(name != NULL ? NAME : NULL);
}

static int open(const char *name)
{
	CHECK(!strcmp(name, "music"));
	s_asked.opens++;
	return nav_visit(NAME);
}

static void plays(bool playing, uint32_t position)
{
	const struct dc_phone_music m = { .state = DC_MUSIC_TRACK,
					  .playing = playing,
					  .position_ms = position,
					  .rate_percent = 100 };

	CHECK_EQ(dc_publish(&dc_phone_music, &m, sizeof(m)), DC_OK);
	run_for(30);
}

static unsigned int s_frames;

static void count_frame(void)
{
	s_frames++;
}

static int by_sign(int enters)
{
	lv_obj_t *view = test_sys_view, *sign;
	uint32_t had = lv_obj_get_child_count(view);
	size_t at = root_index();
	lv_mem_monitor_t before, after;
	lv_area_t a;
	int32_t x, y;

	plays(false, 0);
	signs_show(view);
	run_for(300);
	CHECK_EQ(lv_obj_get_child_count(view), had + 1);
	sign = lv_obj_find_by_name(view, "music");
	CHECK(sign != NULL);
	if (sign == NULL)
		return enters;
	CHECK(lv_obj_is_hidden(sign));
	plays(true, 1000);
	CHECK(!lv_obj_is_hidden(sign));
	lv_obj_update_layout(view);
	lv_obj_get_coords(sign, &a);
	CHECK(lv_area_get_width(&a) >= 72 && lv_area_get_height(&a) >= 72);
	x = (a.x1 + a.x2) / 2;
	y = (a.y1 + a.y2) / 2;
	/* Another position, line or volume is none of its business */
	run_for(300);
	s_frames = 0;
	frame_hook = count_frame;
	for (uint32_t i = 2; i < 10; i++)
		plays(true, i * 1000);
	run_for(1000);
	frame_hook = NULL;
	CHECK_EQ(s_frames, 0);

	/* A tap */
	pm_set_destinations((struct pm_destinations){ expect, open });
	finger(0, x, y, true);
	run_for(60);
	CHECK(s_asked.expects == 1 && nav_busy());
	CHECK_EQ(test_surface_enters, enters);
	finger(0, x, y, false);
	CHECK_EQ(s_asked.opens, 1);
	until_slide(++enters);
	run_for(SLIDE_MS);
	visiting(enters, __LINE__);
	CHECK(wm_input(&s_press));
	run_for(SLIDE_MS);
	at_root(enters, __LINE__);

	/* The same finger may swipe the strip, and has asked for nothing then */
	finger(0, x, y, true);
	run_for(60);
	CHECK(nav_busy());
	for (int i = 1; i <= 10; i++)
		finger(16, x - 12 * i, y, true);
	finger(16, x - 130, y, false);
	run_for(SLIDE_MS + 200);
	CHECK_EQ(root_index(), at + 1);
	CHECK(!nav_busy());
	CHECK_EQ(test_surface_enters, enters);
	CHECK_EQ(s_asked.opens, 1);
	swipe(60, 120, 150, 0, 10, 16, false);
	run_for(SLIDE_MS + 200);
	CHECK_EQ(root_index(), at);
	at_root(enters, __LINE__);

	/* The music stops under the finger */
	finger(0, x, y, true);
	run_for(60);
	plays(false, 0);
	CHECK(lv_obj_is_hidden(sign));
	finger(16, x, y, false);
	run_for(200);
	if (nav_busy())
		CHECK(s_asked.opens == 2);
	else
		at_root(enters, __LINE__);
	pm_set_destinations((struct pm_destinations){ nav_visit_expect, nav_visit });

	signs_raise();
	CHECK(lv_obj_get_child(view, -1) == lv_obj_get_parent(sign));
	signs_drop();
	run_for(50);
	CHECK_EQ(lv_obj_get_child_count(view), had);
	/* Dropped before it was built, it is not built any more, there or anywhere */
	lv_mem_monitor(&before);
	signs_show(view);
	signs_drop();
	run_for(300);
	CHECK_EQ(lv_obj_get_child_count(view), had);
	lv_mem_monitor(&after);
	CHECK_EQ(after.used_cnt, before.used_cnt);
	return enters;
}

void test_visit(void)
{
	int enters = 0;

	run_for(200);
	CHECK(on_top("root") && root_index() == 0);
	CHECK_EQ(am_activate(NULL), 0);
	test_surface_enters = test_surface_leaves = test_surface_answer = 0;
	(void)test_surface_told("");
	enters = by_function(enters);
	enters = in_between(enters);
	enters = without_motion(enters);
	(void)by_sign(enters);
	(void)test_surface_told("");
}
