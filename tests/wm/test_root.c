// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * wm tests: the root, on a strip of the tests' system page and the apps hello0 to hello3, driven
 * by the finger. With the system page in the middle, there is no foreground app, and a finger
 * held on it is the system page's. hello0 and hello1 come with the counts the app manager's test
 * left them at.
 */
#include "harness.h"

#include "gui/compositor.h"
#include "gui/gui.h"
#include "gui/honeycomb.h"
#include "gui/transition.h"
#include "wm/app_manager.h"
#include "wm/input.h"
#include "wm/launcher.h"
#include "wm/wm.h"
#include "wm/layer.h"
#include "wm/root.h"
#include "wm/navigation.h"
#include "wm/page_manager.h"

#include <string.h>

#define N    5
#define SLOP CONFIG_JANUS_GESTURE_SLOP_PX

static const struct root_entry s_strip[N] = {
	ROOT_SYS(&test_sys_page), ROOT_APP("hello0"), ROOT_APP("hello1"),
	ROOT_APP("hello2"),	  ROOT_APP("hello3"),
};

/* The app at place i, NULL for the system page's */
static const struct am_app *app_at(size_t i)
{
	return s_strip[i].app != NULL ? am_find(s_strip[i].app) : NULL;
}

struct label_find {
	const char *text;
	lv_obj_t *found;
};

static lv_obj_tree_walk_res_t find_cb(lv_obj_t *obj, void *user)
{
	struct label_find *f = user;

	if (lv_obj_check_type(obj, &lv_label_class) && strcmp(lv_label_get_text(obj), f->text) == 0)
		f->found = obj;
	return LV_OBJ_TREE_WALK_NEXT;
}

/* Whether the home page of the app at place i is built and has a label with this text */
static bool has(size_t i, const char *text)
{
	struct label_find f = { text, NULL };
	lv_obj_t *p = root_host(i);

	if (p == NULL)
		return false;
	lv_obj_tree_walk(p, find_cb, &f);
	return f.found != NULL;
}

static bool hidden(size_t i)
{
	return lv_obj_is_hidden(root_host(i));
}

/* Turns of the gui until the slide is over; the last is the one it ended in */
static void until_still(void)
{
	for (int i = 0; i < 200 && tr_busy(); i++) {
		osal_sleep_ms(5);
		gui_step();
	}
	CHECK(!tr_busy());
}

/* What the first frame drawn after the slide that watch_frames() came before showed */
static struct {
	/* The place of the neighbour to be built */
	size_t at;
	int frames;
	/* A slide's images still there; the neighbour built already */
	bool images;
	bool built;
} s_seen;

/* The pictures of a slide there are beside the pages */
static int pictures(void)
{
	lv_obj_t *stage = lv_obj_get_parent(root_host(root_index()));
	int n = 0;

	for (uint32_t i = 0; i < lv_obj_get_child_count(stage); i++)
		n += lv_obj_check_type(lv_obj_get_child(stage, (int32_t)i), &lv_image_class);
	return n;
}

static void first_frame(void)
{
	if (tr_busy() || s_seen.frames++ > 0)
		return;
	s_seen.images = pictures() > 0;
	s_seen.built = root_host(s_seen.at) != NULL;
}

/* Look at the frame the next slide ends on, or at the next one without a slide. The turn a slide
 * ends in may draw it, and the neighbour at place at be built in that turn too */
static void watch_frames(size_t at)
{
	memset(&s_seen, 0, sizeof(s_seen));
	s_seen.at = at;
	frame_hook = first_frame;
}

/*
 * Turns of the gui, 5 ms apart, until the neighbour of watch_frames() is built, after the slide
 * that just ended: the frame that slide ends on, without its images, is drawn first
 */
static void until_built(void)
{
	size_t at = s_seen.at;

	for (int i = 0; i < 100 && root_host(at) == NULL; i++) {
		osal_sleep_ms(5);
		gui_step();
	}
	frame_hook = NULL;
	CHECK(root_host(at) != NULL);
	CHECK(s_seen.frames > 0);
	CHECK(!s_seen.images);
	CHECK(!s_seen.built);
}

/*
 * Where the root is: which place is in the middle, its app in front with all others suspended,
 * or none in front and every app suspended if it is the system page; with the pages either side
 * of it built, but the one on the side it came from, if any, not yet. The system page is made
 * only while its page is built: once per time it is built, deleted with it
 */
static void check_at(size_t index, int came)
{
	const struct am_app *mid = app_at(index);
	static size_t started = 2; /* hello0 and hello1 from test_am */

	if (index > started)
		started = index;

	CHECK_EQ(root_index(), index);
	CHECK(am_find(root_current()) == mid);
	CHECK(am_foreground() == mid);
	for (size_t i = 0; i < N; i++) {
		const struct am_app *a = app_at(i);
		bool near = i + 1 >= index && i <= index + 1;
		bool built = near && !(came != 0 && (int)i == (int)index + came);

		if (a != NULL)
			CHECK_EQ(am_state(a),
				 a == mid ? AM_FOREGROUND :
					    (i > started ? AM_NOT_RUNNING : AM_SUSPENDED));
		CHECK_EQ(root_host(i) != NULL, built);
		if (built)
			CHECK_EQ(hidden(i), i != index);
	}
	CHECK_EQ(test_sys_created - test_sys_destroyed, root_host(0) != NULL ? 1 : 0);
	if (root_host(0) != NULL)
		CHECK(has(0, TEST_SYS_TEXT));
}

/* The strip at rest has pictures of the page in the middle and of its neighbours, whatever kind of
 * page they are, and a swipe draws none: it is taken back here. On a page that is a list, a finger
 * has the list's own picture drawn as well */
static void check_ready(int32_t dx)
{
	size_t one = 2u * (size_t)lv_display_get_horizontal_resolution(NULL) *
		     (size_t)lv_display_get_vertical_resolution(NULL);
	size_t pages = 1u + (root_index() > 0) + (root_index() + 1 < N), bytes;

	run_for(1000);
	bytes = gui_surface_bytes();
	CHECK(bytes >= pages * one);
	swipe(120, 120, dx, 0, 4, 40, true);
	CHECK(tr_busy());
	CHECK_EQ(gui_surface_bytes(), bytes);
	finger(120, 120 + dx, 120, false);
	until_still();
	CHECK_EQ(gui_surface_bytes(), bytes);
}

/* A tap on a control that opens a page, by a finger that moves a little across on the strip: the
 * strip follows it and springs back, and the page prepared meanwhile opens at once */
static void check_wobble(void)
{
	struct label_find button = { "next", NULL }, second = { "second page", NULL };
	size_t index = root_index();
	lv_area_t at;
	int32_t x, y;

	lv_obj_tree_walk(root_host(index), find_cb, &button);
	CHECK(button.found != NULL);
	if (!button.found)
		return;
	lv_obj_scroll_to_view_recursive(button.found, LV_ANIM_OFF);
	lv_obj_update_layout(button.found);
	lv_obj_get_coords(button.found, &at);
	x = (at.x1 + at.x2) / 2;
	y = (at.y1 + at.y2) / 2;
	/* Before anything of the page is built */
	finger(0, x, y, true);
	finger(0, x - SLOP / 2, y, true);
	CHECK(tr_busy() && hidden(index));
	run_for(400);
	/* Still there, moved by as much; the page is built, unseen, and not opened */
	CHECK(tr_busy() && hidden(index));
	CHECK(!pm_open_pending());
	lv_obj_tree_walk(lv_screen_active(), find_cb, &second);
	CHECK(second.found != NULL);
	finger(0, x - SLOP / 2, y, false);
	CHECK(!hidden(index));
	CHECK_EQ(root_index(), index);
	CHECK(pm_open_pending());
	for (int i = 0; i < 4 && pm_open_pending(); i++)
		run_for(5);
	CHECK(!pm_open_pending());
	until_still();
	CHECK_EQ(pm_depth(), 1);
	pm_unwind();
	CHECK_EQ(pm_depth(), 0);
	CHECK(!hidden(index));
	run_for(100);
}

/* A drag across, let go slowly; dx < 0 for the next app */
static void drag(int32_t dx)
{
	swipe(dx < 0 ? 180 : 60, 120, dx, 0, 8, 50, false);
}

/* Over to the app beside, in the direction dx, and its new neighbour, if it has one */
static void go(int32_t dx, size_t to)
{
	int came = dx < 0 ? 1 : -1;
	bool more = (int)to + came >= 0 && (int)to + came < N;

	if (more)
		watch_frames(to + came);
	drag(dx);
	until_still();
	check_at(to, more && root_host(to + came) != NULL ? 0 : came);
	if (more)
		until_built();
	check_at(to, 0);
}

/* A drag across that starts on the button of the page in the middle that counts its taps */
static void check_no_click(int32_t dx)
{
	struct label_find button = { "tap", NULL };
	char text[16];
	lv_area_t at;
	int n = 0;

	while (n < 10 && (snprintf(text, sizeof(text), "tapped %d", n), !has(root_index(), text)))
		n++;
	lv_obj_tree_walk(root_host(root_index()), find_cb, &button);
	CHECK(n < 10 && button.found != NULL);
	if (!button.found)
		return;
	lv_obj_scroll_to_view_recursive(button.found, LV_ANIM_OFF);
	lv_obj_update_layout(button.found);
	lv_obj_get_coords(button.found, &at);
	CHECK(at.y1 >= 0 && at.y2 < lv_display_get_vertical_resolution(NULL));
	swipe((at.x1 + at.x2) / 2, (at.y1 + at.y2) / 2, dx, 0, 4, 16, true);
	CHECK(!tr_busy());
	finger(16, (at.x1 + at.x2) / 2 + dx, (at.y1 + at.y2) / 2, false);
	run_for(100);
	CHECK(has(root_index(), text));
	CHECK_EQ(pm_depth(), 0);
	/* As a tap there does */
	finger(0, (at.x1 + at.x2) / 2, (at.y1 + at.y2) / 2, true);
	finger(20, (at.x1 + at.x2) / 2, (at.y1 + at.y2) / 2, false);
	run_for(100);
	CHECK(!has(root_index(), text));
}

static void check_start(void)
{
	static const struct root_entry neither[] = { ROOT_APP("hello0"), { 0 } };
	static const struct root_entry both[] = {
		{ .app = "hello0", .sys = &test_sys_page },
	};
	static const struct root_entry unknown[] = { ROOT_SYS(&test_sys_page), ROOT_APP("hello") };

	CHECK_EQ(nav_start(NULL, N, 0), -1);
	CHECK_EQ(nav_start(s_strip, 0, 0), -1);
	CHECK_EQ(nav_start(s_strip, N, N), -1);
	/* Each of these is turned down before anything is done, and leaves it to be started */
	CHECK_EQ(nav_start(neither, 2, 0), -1);
	CHECK_EQ(nav_start(both, 1, 0), -1);
	CHECK_EQ(nav_start(unknown, 2, 0), -1);
	CHECK(root_current() == NULL);
	CHECK_EQ(root_size(), 0);
	CHECK(root_sys(0) == NULL);

	/*
	 * Only apps from the preceding test have started. The system page is
	 * centered and has no foreground app. Hello0 follows the first frame.
	 */
	test_sys_created = 0;
	test_sys_destroyed = 0;
	{
		const struct root_entry broken[] = { ROOT_SYS(&test_sys_broken) };

		CHECK_EQ(nav_start(broken, 1, 0), -1);
		CHECK_EQ(root_size(), 0);
		CHECK_EQ(layer_count(), 0);
		CHECK(am_foreground() == NULL);
	}
	CHECK_EQ(nav_start(s_strip, N, 0), 0);
	CHECK_EQ(nav_start(s_strip, N, 0), -1);
	/* As wm_start() does, so the root's press has a menu to open */
	launcher_prepare();
	CHECK_EQ(root_size(), N);
	for (size_t i = 0; i < N; i++) {
		CHECK(am_find(root_app(i)) == app_at(i));
		CHECK(root_sys(i) == s_strip[i].sys);
	}
	CHECK(root_app(N) == NULL);
	CHECK(root_sys(N) == NULL);
	CHECK(root_host(N) == NULL);
	CHECK_EQ(test_sys_created, 1);
	CHECK(root_host(1) == NULL);
	watch_frames(1);
	until_built();
	check_at(0, 0);
	{
		nav_token_t r = nav_prepare("hello0");

		CHECK(r != 0);
		CHECK(nav_host(r) == root_host(1));
		CHECK(nav_prepare("hello2") == 0);
		nav_cancel(r);
		CHECK(nav_prepare("missing") == 0);
		r = nav_prepare("hello3");
		CHECK(r != 0);
		nav_cancel(r);
		CHECK_EQ(am_state(am_find("hello3")), AM_NOT_RUNNING);
		check_at(0, 0);
	}
	CHECK(layer_top() != NULL && strcmp(layer_top()->name, "root") == 0);
	CHECK_EQ(layer_count(), 1);
}

/* A finger held still at the middle for ms, and let go */
static void hold_for(uint32_t ms)
{
	finger(0, 120, 120, true);
	finger(ms, 120, 120, true);
	finger(20, 120, 120, false);
	run_for(20);
}

/*
 * Holds on the system page in the middle: taken at CONFIG_JANUS_GESTURE_HOLD_MS, not a moment
 * before, nor once the finger moved; left to LVGL, a tap on the page, when the page says so or
 * has no use for holds
 */
static void check_holds(void)
{
	int (*saved)(void) = test_sys_page.hold;
	int held = test_sys_held;
	int clicked = test_sys_clicked;

	hold_for(CONFIG_JANUS_GESTURE_HOLD_MS - 1);
	CHECK_EQ(test_sys_held, held);
	CHECK_EQ(test_sys_clicked, clicked + 1);

	hold_for(CONFIG_JANUS_GESTURE_HOLD_MS);
	CHECK_EQ(test_sys_held, held + 1);
	/* Taken: LVGL does not see the press end in a tap */
	CHECK_EQ(test_sys_clicked, clicked + 1);

	/*
	 * Moved past the drag distance first, to the right: a drag the root's rule for the
	 * previous app is asked about and does not take, nothing being on the left; then still,
	 * and no hold
	 */
	finger(0, 120, 120, true);
	finger(20, 120 + CONFIG_JANUS_GESTURE_SLOP_PX, 120, true);
	finger(CONFIG_JANUS_GESTURE_HOLD_MS, 120 + CONFIG_JANUS_GESTURE_SLOP_PX, 120, true);
	finger(20, 120 + CONFIG_JANUS_GESTURE_SLOP_PX, 120, false);
	run_for(20);
	CHECK_EQ(test_sys_held, held + 1);

	/* Not taken this time: LVGL's, a tap */
	clicked = test_sys_clicked;
	test_sys_hold_result = -1;
	hold_for(CONFIG_JANUS_GESTURE_HOLD_MS);
	CHECK_EQ(test_sys_held, held + 2);
	CHECK_EQ(test_sys_clicked, clicked + 1);
	test_sys_hold_result = 0;

	/* No use for holds: not asked */
	test_sys_page.hold = NULL;
	hold_for(CONFIG_JANUS_GESTURE_HOLD_MS);
	CHECK_EQ(test_sys_held, held + 2);
	CHECK_EQ(test_sys_clicked, clicked + 2);
	test_sys_page.hold = saved;
	check_at(0, 0);
}

/* A crown press, through the layer on top as the port delivers it */
static bool crown_press(void)
{
	const struct wm_input event = { .kind = WM_INPUT_CROWN_PRESS };

	return wm_input(&event);
}

/* Open the menu with the clock in the middle, wherever the grid was left. Then force the real AM
 * low water mark while switching between two already resident applications. */
static void check_pressure_eviction(void)
{
	const struct am_app *a = am_find("hello0"), *b = am_find("hello1");
	struct osal_heap_stats heap;
	void **blocks = NULL;
	unsigned reserve = CONFIG_JANUS_APP_STACK_SIZE;

	CHECK(crown_press());
	run_for(700);
	finger(10, 120, 120, true);
	finger(50, 90, 120, true);
	finger(120, 90, 120, false);
	run_for(500);
	CHECK(launcher_viewport().x < 0);
	CHECK(crown_press());
	run_for(700);
	CHECK(crown_press());
	run_for(700);
	CHECK(!launcher_viewport().x && !launcher_viewport().y);
	CHECK_EQ(launcher_viewport().zoom, HONEY_NORMAL_ZOOM);
	CHECK(crown_press());
	run_for(700);
	wm_poll();
	CHECK(am_foreground() == a);
	CHECK(!am_take_pressure_eviction());

	osal_heap_stats(&heap);
	for (size_t chunk = 32768; chunk >= 128; chunk /= 2) {
		while (heap.size - heap.used > reserve + chunk) {
			void **block = osal_malloc(chunk);
			if (!block)
				break;
			*block = blocks;
			blocks = block;
			osal_heap_stats(&heap);
		}
	}
	CHECK(heap.size - heap.used < 2 * reserve);
	CHECK_EQ(am_set_foreground(b), 0);
	while (blocks) {
		void **next = *blocks;
		osal_free(blocks);
		blocks = next;
	}
	CHECK(am_foreground() == b);
	CHECK_EQ(am_state(a), AM_RECLAIMING);
	run_for(80);
	wm_poll();
	CHECK_EQ(launcher_viewport().zoom, 0);
	CHECK(crown_press());
	run_for(700);
	CHECK_EQ(launcher_viewport().x, 0);
	CHECK_EQ(launcher_viewport().zoom, HONEY_NORMAL_ZOOM);
	CHECK(crown_press());
	run_for(700);
	CHECK(am_foreground() == b);
	printf("launcher reclaimed with %u bytes free\n", (unsigned)(heap.size - heap.used));
}

/* No GUI turn between opening the menu and cancelling it. The former
 * foreground runtime cannot be restarted until the reaper has run. */
static void check_reclaim_during_open(void)
{
	const struct am_app *before = am_foreground();
	lv_obj_t *grid;

	CHECK(before != NULL);
	launcher_reclaim();
	CHECK(crown_press());
	am_trim(0);
	CHECK_EQ(am_state(before), AM_RECLAIMING);
	CHECK(crown_press());
	run_for(500);
	CHECK(layer_top() && !strcmp(layer_top()->name, "launcher"));
	grid = lv_obj_get_child(lv_screen_active(), -1);
	CHECK(grid && lv_obj_is_visible(grid));
	CHECK(!launcher_animating());
	finger(10, 120, 120, true);
	finger(50, 90, 120, true);
	finger(120, 90, 120, false);
	run_for(500);
	CHECK(launcher_viewport().x < 0);
	CHECK(crown_press());
	run_for(700);
	CHECK(am_foreground() == before);
	CHECK(!hidden(root_index()));
}

void test_root(void)
{
	int32_t w = lv_display_get_horizontal_resolution(lv_display_get_default());
	int held;

	check_start();

	/* Nothing on the left of the system page: the drag is not taken */
	swipe(60, 120, w / 2, 0, 8, 50, true);
	CHECK(!tr_busy());
	finger(20, 60 + w / 2, 120, false);
	check_at(0, 0);

	/* A quarter of the way, on pictures of both pages; let go slowly: back, nothing changed */
	swipe(180, 120, -w / 4, 0, 8, 50, true);
	CHECK(tr_busy());
	CHECK(hidden(0) && hidden(1));
	CHECK_EQ(pictures(), 2);
	finger(50, 180 - w / 4, 120, false);
	until_still();
	CHECK_EQ(pictures(), 0);
	check_at(0, 0);

	/* Half the way: hello0 is in front; hello1 is built after the frame the slide ends on. The
	 * slide is ended here between two frames */
	watch_frames(2);
	drag(-w / 2);
	CHECK(tr_busy());
	tr_finish(tr_for(root_host(1)));
	CHECK(!tr_busy());
	check_at(1, 1);
	/* Until it is, there is nothing to drag in; a drag that goes back is not kept for it */
	swipe(180, 120, -w / 2, 0, 4, 20, true);
	CHECK(!tr_busy());
	finger(20, 180 - w / 4, 120, true);
	finger(20, 180, 120, false);
	check_at(1, 1);
	until_built();
	check_at(1, 0);
	CHECK(has(1, "tapped 2"));
	{
		nav_token_t stale = nav_prepare("hello0");
		nav_token_t next;

		CHECK(stale && nav_busy());
		drag(-w / 2);
		CHECK(!tr_busy());
		CHECK_EQ(root_index(), 1);
		nav_cancel(stale);
		CHECK(!hidden(1));
		next = nav_prepare("hello1");
		CHECK(next && next != stale);
		nav_cancel(stale);
		CHECK(!nav_host(stale));
		CHECK_EQ(nav_commit(stale), -1);
		CHECK_EQ(nav_commit(next), 0);
		CHECK(hidden(1) && !hidden(2));
		CHECK_EQ(nav_commit(next), -1);
		CHECK_EQ(nav_leave(stale), -1);
		nav_cancel(next);
		CHECK(am_foreground() == am_find("hello1"));
		CHECK_EQ(nav_leave(next), 0);
		CHECK(!nav_busy() && hidden(2) && !hidden(1));
		check_at(1, 0);
	}

	/* On to hello3, a page built and one deleted each time; the system page's first */
	go(-w / 2, 2);
	CHECK(has(2, "tapped 1"));
	CHECK_EQ(test_sys_destroyed, 1);
	check_ready(-w / 6);
	check_ready(w / 6);
	check_wobble();
	go(-w / 2, 3);
	go(-w / 2, 4);
	/* Nothing on the right of hello3 either: nothing moves, and nothing is clicked for it */
	check_no_click(-w / 3);
	check_at(4, 0);

	/* And back, the same way; pages built again show what they showed */
	go(w / 2, 3);
	go(w / 2, 2);
	go(w / 2, 1);
	CHECK(has(1, "tapped 2"));
	/* Built again once hello0 was in the middle */
	CHECK_EQ(test_sys_created, 2);
	/* A hold on an app's page is LVGL's, the app's long press: the system page is not asked */
	held = test_sys_held;
	hold_for(CONFIG_JANUS_GESTURE_HOLD_MS);
	CHECK_EQ(test_sys_held, held);
	check_at(1, 0);

	/*
	 * A press while it slides settles it at once, there and then: hello0 is gone from the
	 * middle before the gui takes another turn, though its picture is still on its way out
	 */
	swipe(60, 120, w / 2, 0, 4, 20, false);
	CHECK(tr_busy());
	finger(0, 120, 120, true);
	CHECK(tr_busy());
	check_at(0, -1);
	finger(20, 120, 120, false);
	check_at(0, 0);
	until_still();
	CHECK_EQ(pictures(), 0);
	check_at(0, 0);

	/* The next swipe comes before its page is built: the page follows as soon as it is there */
	watch_frames(2);
	drag(-w / 2);
	CHECK(tr_busy());
	swipe(180, 120, -SLOP, 0, 1, 20, true);
	check_at(1, 1);
	CHECK(tr_for(root_host(1)) == NULL);
	for (int i = 0; i < 100 && root_host(2) == NULL; i++) {
		osal_sleep_ms(5);
		gui_step();
	}
	frame_hook = NULL;
	CHECK(root_host(2) != NULL);
	finger(20, 180 - 2 * SLOP, 120, true);
	CHECK(tr_for(root_host(1)) != NULL && tr_for(root_host(1)) == tr_for(root_host(2)));
	finger(20, 180 - 3 * SLOP, 120, false);
	until_still();
	check_at(1, 0);
	go(w / 2, 0);

	/* Two swipes, the second over before the page it is for is there: that one counts too */
	drag(-w / 2);
	swipe(180, 120, -w / 2, 0, 4, 16, false);
	check_at(1, 1);
	for (int i = 0; i < 200 && root_index() != 2; i++) {
		osal_sleep_ms(5);
		gui_step();
	}
	CHECK_EQ(root_index(), 2);
	until_still();
	watch_frames(3);
	for (int i = 0; i < 100 && root_host(3) == NULL; i++) {
		osal_sleep_ms(5);
		gui_step();
	}
	frame_hook = NULL;
	check_at(2, 0);
	go(w / 2, 1);
	go(w / 2, 0);

	check_holds();
	{
		const struct am_app *a = am_find("hello0"), *b = am_find("hello1");
		struct am_stats stats;
		int ready;
		CHECK_EQ(am_activate(a), 0);
		CHECK_EQ(am_activate(b), 0);
		am_trim(0);
		CHECK_EQ(am_state(b), AM_FOREGROUND);
		CHECK_EQ(am_state(a), AM_RECLAIMING);
		CHECK_EQ(am_activate(a), -1);
		CHECK(am_foreground() == b);
		ready = am_prepare(a);
		for (unsigned i = 0; !ready && i < 1000; i++) {
			osal_sleep_ms(1);
			ready = am_prepare(a);
		}
		CHECK_EQ(ready, 1);
		CHECK_EQ(am_state(a), AM_STARTING);
		am_cancel(a);
		CHECK_EQ(am_state(a), AM_REGISTERED);
		am_hint(a);
		CHECK_EQ(am_state(a), AM_PREPARING);
		am_cancel(a);
		CHECK_EQ(am_activate(a), 0);
		CHECK_EQ(am_state(a), AM_FOREGROUND);
		CHECK_EQ(am_state(b), AM_SUSPENDED);
		am_stats(&stats);
		CHECK(stats.reclaimed >= 3);
		CHECK_EQ(stats.resident, 2);
	}
	check_pressure_eviction();
	check_reclaim_during_open();
}
