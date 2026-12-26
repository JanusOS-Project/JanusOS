// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * wm tests: where a crown event goes. wm_input() gives it to the layer on top alone, and each
 * layer says what it does with it. test_input() checks that with spy layers, then the menu's ops
 * with no layer involved; test_input_layers() checks the firmware's own layers once the root test
 * has attached the strip, with spies standing in for the menu: a press is the menu's, and a turn
 * is the page the layer shows, when that page has a crown target, as hello3's pages have, and
 * nobody's otherwise.
 *
 * And when it goes there: the first contacts of a turn wait for a press that would claim them
 * (wm/layer/crown_guard.h). test_input() has that at its own timer, with the spies;
 * test_input_press() presses the crown as a finger does, over each kind of page, and looks for a
 * pixel that moves.
 */
#include "harness.h"

#include "datacenter/topics/system.h"
#include "gui/gui.h"
#include "gui/crown.h"
#include "gui/preload.h"
#include "gui/transition.h"
#include "layer/crown_guard.h"
#include "wm/app_manager.h"
#include "wm/input.h"
#include "wm/layer.h"
#include "wm/navigation.h"
#include "wm/page_manager.h"
#include "wm/root.h"

#include <string.h>

static const struct wm_input s_press = { .kind = WM_INPUT_CROWN_PRESS };
static const struct wm_input s_turn = { .kind = WM_INPUT_CROWN_TURN, .steps = -3, .phases = -12 };

/* What a spy layer was asked, and what it answers */
struct spy {
	unsigned calls;
	enum wm_input_kind kind;
	int steps, phases;
	bool answer;
};

static struct spy s_spies[3];

static bool take(const struct layer *layer, const struct wm_input *ev);

/* Two layers with a handler around one without */
static const struct layer s_layers[3] = {
	{ .name = "spy low", .input = take },
	{ .name = "spy deaf" },
	{ .name = "spy high", .input = take },
};

/* Records the event as it arrived, and answers as told */
static bool take(const struct layer *layer, const struct wm_input *ev)
{
	struct spy *spy = &s_spies[layer - s_layers];

	spy->calls++;
	spy->kind = ev->kind;
	spy->steps = ev->steps;
	spy->phases = ev->phases;
	return spy->answer;
}

static unsigned asks(void)
{
	return s_spies[0].calls + s_spies[1].calls + s_spies[2].calls;
}

/* The menu's ops, counted */
static unsigned s_opens, s_backs;
static bool s_menu_takes = true;

static bool spy_open(void)
{
	s_opens++;
	return s_menu_takes;
}

static bool spy_back(void)
{
	s_backs++;
	return s_menu_takes;
}

static const struct nav_menu_ops s_ops = { .open = spy_open, .back = spy_back };

/* A crown turn of so many steps and phases: whether the layer on top takes it */
static bool crown_turn(int steps, int phases)
{
	const struct wm_input ev = { .kind = WM_INPUT_CROWN_TURN,
				     .steps = steps,
				     .phases = phases };

	return wm_input(&ev);
}

/* The crown and its key left alone until the next contacts wait again */
static void crown_rests(void)
{
	run_for(2 * LV_MAX(CROWN_REST_MS, CROWN_RELEASE_MS));
}

/* The spy on top was asked for a turn of so many steps and phases, that alone, since the last
 * look */
static void turned(struct spy *spy, int steps, int phases, unsigned int line)
{
	if (spy->calls != 1 || spy->kind != WM_INPUT_CROWN_TURN || spy->steps != steps ||
	    spy->phases != phases) {
		printf("  FAIL %s:%u: asked %u times, last for %d steps and %d phases\n", __FILE__,
		       line, spy->calls, spy->steps, spy->phases);
		test_failures++;
	}
	spy->calls = 0;
}

static unsigned lv_timers(void)
{
	unsigned n = 0;

	for (lv_timer_t *t = lv_timer_get_next(NULL); t != NULL; t = lv_timer_get_next(t))
		n++;
	return n;
}

static void screen(enum dc_screen_state state)
{
	const struct dc_system_screen s = { .state = state };

	CHECK_EQ(dc_publish(&dc_system_screen, &s, sizeof(s)), DC_OK);
	gui_step();
}

/* When the layer on top is given what the crown turns from rest, and in a turn, with a spy there */
static void check_wait(void)
{
	struct spy *spy = &s_spies[0];
	unsigned timers;

	crown_rests();
	timers = lv_timers();
	layer_push(&s_layers[0]);
	spy->calls = 0;
	spy->answer = true;
	for (int dir = -1; dir <= 1; dir += 2) {
		uint32_t from = lv_tick_get(), late;

		/* A slow turn's first contact comes late, by itself, and whole */
		CHECK(!crown_turn(0, dir));
		CHECK_EQ(lv_timers(), timers + 1);
		run_for(CROWN_HOLD_MS / 4);
		CHECK_EQ(spy->calls, 0);
		while (spy->calls == 0 && lv_tick_elaps(from) < 5 * CROWN_HOLD_MS)
			run_for(5);
		late = lv_tick_elaps(from);
		CHECK(late >= CROWN_HOLD_MS && late < 2 * CROWN_HOLD_MS);
		turned(spy, 0, dir, __LINE__);
		/* Nothing is left that would wake an idle watch */
		CHECK_EQ(lv_timers(), timers);
		/* From then on none waits, and each comes as it is */
		for (int i = 0; i < 6; i++) {
			CHECK(crown_turn(i == 3 ? dir : 0, dir));
			turned(spy, i == 3 ? dir : 0, dir, __LINE__);
			run_for(CROWN_REST_MS / 6);
			CHECK_EQ(spy->calls, 0);
		}
		CHECK_EQ(lv_timers(), timers);
		crown_rests();

		/* Three come as one, and with the fourth all of them at once */
		CHECK(!crown_turn(0, dir));
		CHECK(!crown_turn(0, 2 * dir));
		CHECK_EQ(lv_timers(), timers + 1);
		CHECK_EQ(spy->calls, 0);
		run_for(2 * CROWN_HOLD_MS);
		turned(spy, 0, 3 * dir, __LINE__);
		crown_rests();
		CHECK(!crown_turn(0, 3 * dir));
		CHECK(crown_turn(dir, dir));
		turned(spy, dir, 4 * dir, __LINE__);
		CHECK_EQ(lv_timers(), timers);
		run_for(2 * CROWN_HOLD_MS);
		CHECK_EQ(spy->calls, 0);
		crown_rests();

		/* There and back is nothing */
		CHECK(!crown_turn(0, dir));
		CHECK(!crown_turn(0, -dir));
		run_for(2 * CROWN_HOLD_MS);
		CHECK_EQ(spy->calls, 0);
		CHECK_EQ(lv_timers(), timers);
	}

	/* The layer that leaves a turn leaves a late one too, to nobody below it */
	spy->answer = false;
	CHECK(!crown_turn(1, 4));
	turned(spy, 1, 4, __LINE__);
	crown_rests();
	spy->answer = true;

	/* Another layer comes on top while a contact waits: it gets none of it */
	CHECK(!crown_turn(0, 1));
	layer_push(&s_layers[2]);
	s_spies[2].calls = 0;
	run_for(2 * CROWN_HOLD_MS);
	CHECK_EQ(asks(), 0);
	CHECK_EQ(lv_timers(), timers);
	/* Nor does it get what the one below was turned by, with its own */
	layer_remove(&s_layers[2]);
	CHECK(!crown_turn(0, 3));
	layer_push(&s_layers[2]);
	CHECK(!crown_turn(0, 1));
	CHECK_EQ(asks(), 0);
	run_for(CROWN_HOLD_MS + CROWN_REST_MS / 4);
	CHECK_EQ(spy->calls, 0);
	turned(&s_spies[2], 0, 1, __LINE__);
	/* A turn that goes on does so in the layer that comes on top */
	layer_remove(&s_layers[2]);
	CHECK(crown_turn(0, 1));
	turned(spy, 0, 1, __LINE__);
	crown_rests();

	/* The screen goes dark while a contact waits, and is on again before the time is over */
	CHECK(!crown_turn(0, 1));
	screen(DC_SCREEN_OFF);
	CHECK_EQ(lv_timers(), timers);
	screen(DC_SCREEN_ON);
	run_for(2 * CROWN_HOLD_MS);
	CHECK_EQ(spy->calls, 0);

	/* A press is there at once, and takes with it what waits, once */
	CHECK(!crown_turn(0, 1));
	CHECK(wm_input(&s_press));
	CHECK_EQ(spy->calls, 1);
	CHECK_EQ(spy->kind, WM_INPUT_CROWN_PRESS);
	CHECK_EQ(lv_timers(), timers);
	run_for(2 * CROWN_HOLD_MS);
	CHECK_EQ(spy->calls, 1);
	crown_rests();
	/* So does a key that only wakes the screen, and no layer hears of that */
	spy->calls = 0;
	CHECK(!crown_turn(0, 1));
	wm_crown_key(true);
	CHECK(!crown_turn(1, 4));
	CHECK(!crown_turn(5, 20));
	wm_crown_key(false);
	CHECK(!crown_turn(0, 3));
	run_for(2 * CROWN_HOLD_MS);
	CHECK_EQ(spy->calls, 0);
	/* A whole detent beside a press is a turn */
	wm_crown_key(true);
	wm_crown_key(false);
	CHECK(!crown_turn(0, 3));
	CHECK(crown_turn(1, 2));
	turned(spy, 1, 5, __LINE__);
	layer_remove(&s_layers[0]);
	spy->calls = 0;
	spy->answer = false;
	crown_rests();
}

/* What a side press does that no layer takes */
static unsigned s_sides;
static bool s_side_takes = true;

static bool spy_side(void)
{
	s_sides++;
	return s_side_takes;
}

/* What is told of its key */
static unsigned s_readies;
static bool s_ready;

static void spy_ready(bool down)
{
	s_readies++;
	s_ready = down;
}

static const struct wm_side_ops s_side_ops = { spy_side, spy_ready };

/* The side key's rule, with spies: the layer on top first, and what that leaves is the registered
 * function's, but for a modal layer. The crown's events have no such thing */
static void check_side(void)
{
	static const struct wm_input side = { .kind = WM_INPUT_SIDE_PRESS };
	struct spy *spy = &s_spies[0];

	memset(s_spies, 0, sizeof(s_spies));
	/* Nobody registered, and nothing on top */
	layer_push(&s_layers[0]);
	CHECK(!wm_input(&side));
	CHECK_EQ(spy->calls, 1);
	CHECK_EQ(spy->kind, WM_INPUT_SIDE_PRESS);
	layer_remove(&s_layers[0]);
	wm_side_key(true);
	wm_side_register(&s_side_ops);
	CHECK(!wm_input(&side));
	CHECK_EQ(s_sides, 0);
	wm_side_key(true);
	CHECK_EQ(s_readies, 0);

	/* A layer that takes it has it alone; one that leaves it, or has no handler, does not */
	layer_push(&s_layers[0]);
	spy->answer = true;
	CHECK(wm_input(&side));
	CHECK_EQ(s_sides, 0);
	spy->answer = false;
	CHECK(wm_input(&side));
	CHECK_EQ(s_sides, 1);
	layer_push(&s_layers[1]);
	CHECK(wm_input(&side));
	CHECK_EQ(s_sides, 2);
	/* The layer below was not asked */
	CHECK_EQ(spy->calls, 3);
	s_side_takes = false;
	CHECK(!wm_input(&side));
	CHECK_EQ(s_sides, 3);
	s_side_takes = true;
	/* What the crown does and nobody takes stays with nobody */
	CHECK(!wm_input(&s_press));
	CHECK(!wm_input(&s_turn));
	CHECK_EQ(s_sides, 3);
	/* A contact of the crown's that waits is still there after it */
	crown_rests();
	layer_remove(&s_layers[1]);
	spy->answer = true;
	CHECK(!crown_turn(0, 1));
	CHECK(wm_input(&side));
	run_for(2 * CROWN_HOLD_MS);
	CHECK_EQ(spy->kind, WM_INPUT_CROWN_TURN);
	spy->answer = false;
	layer_remove(&s_layers[0]);

	/* A modal layer leaves it to nobody, and nothing is made ready for it. That the key is up
	 * is told all the same: the layer may have come meanwhile */
	CHECK_EQ(layer_push_modal(&s_layers[0]), 0);
	CHECK(!wm_input(&side));
	CHECK_EQ(s_sides, 3);
	wm_side_key(true);
	CHECK_EQ(s_readies, 0);
	wm_side_key(false);
	CHECK_EQ(s_readies, 1);
	CHECK(!s_ready);
	layer_remove(&s_layers[0]);
	layer_push(&s_layers[0]);
	wm_side_key(true);
	CHECK_EQ(s_readies, 2);
	CHECK(s_ready);
	CHECK(wm_input(&side));
	CHECK_EQ(s_sides, 4);
	/* A modal layer that comes while the key is down has not been seen: that press is nobody's,
	 * also if the layer takes the side key. The next one is its own */
	CHECK_EQ(layer_push_modal(&s_layers[2]), 0);
	s_spies[2].answer = true;
	CHECK(!wm_input(&side));
	CHECK_EQ(s_spies[2].calls, 0);
	CHECK_EQ(s_sides, 4);
	wm_side_key(false);
	CHECK(wm_input(&side));
	CHECK_EQ(s_spies[2].calls, 1);
	wm_side_key(true);
	CHECK(wm_input(&side));
	CHECK_EQ(s_spies[2].calls, 2);
	/* And one that has gone while the key is down leaves the press to what is seen now */
	layer_remove(&s_layers[2]);
	CHECK(wm_input(&side));
	CHECK_EQ(s_sides, 5);
	wm_side_key(false);
	CHECK_EQ(s_sides, 5);
	wm_side_register(NULL);
	CHECK(!wm_input(&side));
	CHECK_EQ(s_sides, 5);
	layer_remove(&s_layers[0]);
	memset(s_spies, 0, sizeof(s_spies));
	crown_rests();
}

void test_input(void)
{
	const struct layer *top = layer_top();

	CHECK_EQ(layer_count(), 0);
	CHECK(top == NULL);
	/* Nothing on top: nobody is asked */
	CHECK(!wm_input(&s_press));
	CHECK(!wm_input(&s_turn));
	CHECK_EQ(asks(), 0);

	/* The layer on top alone is asked, and it decides */
	layer_push(&s_layers[2]);
	CHECK(!wm_input(&s_press));
	CHECK_EQ(s_spies[2].calls, 1);
	CHECK_EQ(s_spies[2].kind, WM_INPUT_CROWN_PRESS);
	s_spies[2].answer = true;
	CHECK(wm_input(&s_turn));
	CHECK_EQ(s_spies[2].calls, 2);
	/* The event arrives as it was given */
	CHECK_EQ(s_spies[2].kind, WM_INPUT_CROWN_TURN);
	CHECK_EQ(s_spies[2].steps, -3);
	CHECK_EQ(s_spies[2].phases, -12);

	/* A layer without a handler leaves the event to nobody, not to the layer below */
	layer_push(&s_layers[1]);
	CHECK(!wm_input(&s_press));
	CHECK_EQ(asks(), 2);

	/* So does one whose handler leaves it */
	layer_push(&s_layers[0]);
	CHECK(!wm_input(&s_press));
	CHECK_EQ(s_spies[0].calls, 1);
	CHECK_EQ(asks(), 3);
	s_spies[0].answer = true;
	CHECK(wm_input(&s_press));
	CHECK_EQ(s_spies[0].calls, 2);
	CHECK_EQ(asks(), 4);
	layer_remove(&s_layers[0]);
	layer_remove(&s_layers[1]);
	/* With those gone, the one below is on top, asked again, with the answer it still has */
	CHECK(wm_input(&s_turn));
	CHECK_EQ(s_spies[2].calls, 3);
	CHECK_EQ(asks(), 5);
	layer_remove(&s_layers[2]);
	CHECK_EQ(layer_count(), 0);

	check_wait();
	CHECK_EQ(layer_count(), 0);
	check_side();
	CHECK_EQ(layer_count(), 0);

	/* The menu's ops: nobody's until a menu registers them */
	CHECK(!nav_menu_open());
	CHECK(!nav_menu_back());
	CHECK_EQ(s_opens + s_backs, 0);
	nav_menu_register(&s_ops);
	CHECK(nav_menu_open());
	CHECK_EQ(s_opens, 1);
	CHECK_EQ(s_backs, 0);
	CHECK(nav_menu_back());
	CHECK_EQ(s_opens, 1);
	CHECK_EQ(s_backs, 1);
	/* The menu's answer is the ops' */
	s_menu_takes = false;
	CHECK(!nav_menu_open());
	CHECK(!nav_menu_back());
	CHECK_EQ(s_opens, 2);
	CHECK_EQ(s_backs, 2);
	s_menu_takes = true;
	nav_menu_register(NULL);
	CHECK(!nav_menu_open());
	CHECK(!nav_menu_back());
	CHECK_EQ(s_opens + s_backs, 4);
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

/* A click on the button of this name, on the page the label with this text is on, and the time
 * for the page it opens to slide in: then the app layer is on top */
static void click(const char *text, const char *button)
{
	struct label_find f = { text, NULL };
	lv_obj_t *obj;
	lv_obj_t *b = NULL;

	lv_obj_tree_walk(lv_screen_active(), find_cb, &f);
	obj = f.found;
	while (obj != NULL && b == NULL) {
		obj = lv_obj_get_parent(obj);
		b = obj != NULL ? lv_obj_find_by_name(obj, button) : NULL;
	}
	CHECK(b != NULL);
	if (b != NULL)
		lv_obj_send_event(b, LV_EVENT_CLICKED, NULL);
	for (int i = 0; i < 100 && pm_open_pending(); i++)
		run_for(5);
	CHECK(!pm_open_pending());
	run_for(CONFIG_JANUS_TR_SLIDE_MS + 100);
}

/* Over to the next app, as a drag across the root does it, and the time for the slide */
static void next_app(void)
{
	int32_t w = lv_display_get_horizontal_resolution(lv_display_get_default());

	swipe(180, 120, -w / 2, 0, 8, 50, false);
	for (int i = 0; i < 200 && tr_busy(); i++) {
		osal_sleep_ms(5);
		gui_step();
	}
	CHECK(!tr_busy());
}

/* Whether the layer on top has this name */
static bool on_top(const char *name)
{
	const struct layer *top = layer_top();

	return top && !strcmp(top->name, name);
}

/* Turns of the gui until the home page of the place at is built, as a neighbour is after a slide */
static void wait_built(size_t at)
{
	for (int i = 0; i < 100 && root_host(at) == NULL; i++) {
		osal_sleep_ms(5);
		gui_step();
	}
	CHECK(root_host(at) != NULL);
}

/* Turns of the gui until its motion is over, a page's own scroll from a turn included */
static void wait_still(void)
{
	for (int i = 0; i < 200 && (tr_busy() || nav_busy()); i++) {
		osal_sleep_ms(5);
		gui_step();
	}
	CHECK(!tr_busy());
	CHECK(!nav_busy());
	run_for(CROWN_SCROLL_MS + 60);
}

/* What a page's box holds: an app's page, the root of the tree the loader built, or a system
 * page's content */
static lv_obj_t *page_root(lv_obj_t *host)
{
	return host != NULL ? lv_obj_get_child(host, 0) : NULL;
}

/* How far a page's root is scrolled down its content, once laid out */
static int32_t scroll_top(lv_obj_t *root)
{
	lv_obj_update_layout(root);
	return lv_obj_get_scroll_top(root);
}

/* How far a page's root can scroll down its content, once laid out */
static int32_t scroll_limit(lv_obj_t *root)
{
	lv_obj_update_layout(root);
	return lv_obj_get_scroll_top(root) + lv_obj_get_scroll_bottom(root);
}

void test_input_layers(void)
{
	nav_token_t token;
	const struct am_app *hello0 = am_find("hello0");

	s_opens = s_backs = 0;
	/* The root test leaves the root alone on top. From here the spies stand in for the menu. */
	CHECK_EQ(layer_count(), 1);
	CHECK(on_top("root"));
	nav_menu_register(&s_ops);

	/* The root: a turn is nobody's, a press is the menu's open, and its answer is the root's */
	CHECK(!wm_input(&s_turn));
	CHECK_EQ(s_opens + s_backs, 0);
	CHECK(wm_input(&s_press));
	CHECK_EQ(s_opens, 1);
	CHECK_EQ(s_backs, 0);
	s_menu_takes = false;
	CHECK(!wm_input(&s_press));
	CHECK_EQ(s_opens, 2);
	s_menu_takes = true;

	/*
	 * The root with the system page in the middle, which has no turn operation: a turn is still
	 * nobody's. Given one, the root asks it once with the page's own view and the event as it
	 * came, and its answer is the root's; taken away again, a turn is nobody's.
	 */
	CHECK_EQ(root_index(), 0);
	CHECK(root_sys(0) == &test_sys_page);
	CHECK_EQ(test_sys_turns, 0);
	test_sys_page.turn = test_sys_turn;
	test_sys_turn_answer = true;
	CHECK(crown_turn(2, 7));
	CHECK_EQ(test_sys_turns, 1);
	CHECK(test_sys_turn_view == test_sys_view);
	CHECK(test_sys_turn_view == page_root(root_host(0)));
	CHECK_EQ(test_sys_turn_steps, 2);
	CHECK_EQ(test_sys_turn_phases, 7);
	test_sys_turn_answer = false;
	CHECK(!crown_turn(2, 7));
	CHECK_EQ(test_sys_turns, 2);
	test_sys_page.turn = NULL;
	CHECK(!crown_turn(2, 7));
	CHECK_EQ(test_sys_turns, 2);
	CHECK_EQ(s_opens + s_backs, 2);

	/* A launched app: a turn is its page's, which hello0's leaves; a press, the menu's back */
	token = nav_prepare("hello0");
	CHECK(token != 0);
	if (token) {
		CHECK_EQ(nav_commit(token), 0);
		CHECK(on_top("launched"));
		CHECK(!wm_input(&s_turn));
		CHECK_EQ(s_opens + s_backs, 2);
		CHECK(wm_input(&s_press));
		CHECK_EQ(s_opens, 2);
		CHECK_EQ(s_backs, 1);
		CHECK_EQ(nav_leave(token), 0);
	}
	CHECK(on_top("root"));

	/* A nested page over the root: the same, its page leaving the turn, through the press
	 * navigation gives the page manager at start */
	next_app();
	CHECK_EQ(root_index(), 1);
	CHECK(am_foreground() == hello0);
	click("hello0", "next");
	CHECK(on_top("app"));
	CHECK_EQ(pm_depth(), 1);
	CHECK(!wm_input(&s_turn));
	CHECK_EQ(s_opens + s_backs, 3);
	CHECK(wm_input(&s_press));
	CHECK_EQ(s_opens, 2);
	CHECK_EQ(s_backs, 2);
	pm_unwind();
	CHECK(on_top("root"));
	CHECK_EQ(pm_depth(), 0);

	/*
	 * Over to hello3, whose home page's root is a Scroll the crown turns. Until the next
	 * place is built there is nothing to drag in, so each slide waits for it. With hello2 in
	 * the middle and hello3 built beside it, a turn is nobody's; with hello3 in the middle,
	 * its page takes it, its root being the crown's target there.
	 */
	next_app();
	CHECK_EQ(root_index(), 2);
	wait_built(3);
	next_app();
	CHECK_EQ(root_index(), 3);
	wait_built(4);
	CHECK(!crown_turn(1, 4));
	/*
	 * A launched app over another cell's page: hello3 launched while hello2 is in the middle.
	 * Navigation borrows the page built beside, hello3's, and hides the middle cell's under
	 * the launch, so the page the launched layer shows is not the root's middle cell's, which
	 * has no crown target: a turn is taken, with the launched page, which moves a step, or as
	 * far as it scrolls, the tests' small display overflowing the home page by less than a
	 * step. A launch over the app's own cell, below, cannot tell the two pages apart.
	 */
	token = nav_prepare("hello3");
	CHECK(token != 0);
	if (token) {
		lv_obj_t *page = page_root(nav_host(token));
		int32_t most;

		CHECK_EQ(nav_commit(token), 0);
		CHECK(on_top("launched"));
		CHECK_EQ(root_index(), 3);
		most = scroll_limit(page);
		CHECK(most > 0);
		CHECK(crown_turn(1, 4));
		CHECK(gui_crown_active(page) == page);
		/* The turn's motion over */
		run_for(CROWN_SCROLL_MS + 60);
		CHECK_EQ(scroll_top(page), most < 56 ? most : 56);
		CHECK_EQ(nav_leave(token), 0);
	}
	wait_still();
	CHECK(on_top("root"));
	next_app();
	CHECK_EQ(root_index(), 4);
	CHECK(crown_turn(1, 4));
	CHECK(gui_crown_active(page_root(root_host(4))) == page_root(root_host(4)));
	CHECK_EQ(s_opens + s_backs, 4);
	/* The turn's motion over: with the page moving, navigation will not launch */
	wait_still();

	/*
	 * A launched app over its own cell: hello3 launched with hello3 in the middle. Navigation
	 * borrows the middle cell's page, so the launch shows the very page the root shows, and a
	 * turn is taken with it. This shows the launched layer takes a turn with its page when
	 * that page has a crown target; it does not show the turn goes to the launched page and
	 * not to the root's middle cell's, there being one page for both: launched over another
	 * cell's page, above, it does. Navigation finishes leaving before it will launch again.
	 */
	token = nav_prepare("hello3");
	CHECK(token != 0);
	if (token) {
		CHECK_EQ(nav_commit(token), 0);
		CHECK(on_top("launched"));
		CHECK(crown_turn(1, 4));
		CHECK_EQ(nav_leave(token), 0);
	}
	wait_still();
	/*
	 * hello0 launched while hello3 is in the middle: hello0's home page has no crown target,
	 * so the launch leaves a turn. The root's middle cell, hello3's, is hidden under the
	 * launch, and its page would leave a turn too, hidden as it is: this shows the launch
	 * takes no turn with a page of its own that has no target, not that the turn was not the
	 * middle cell's. Off the root's cells, hello0's home page was dropped, and the root test
	 * released its preloaded page: staged again, for navigation to build it afresh.
	 */
	{
		const struct apps_page *home = apps_resolve(apps_lookup("hello0"), 0);
		enum gui_load state = GUI_LOADING;

		for (int i = 0; i < 500 && state == GUI_LOADING; i++) {
			state = gui_preload(home->path, home->path);
			osal_sleep_ms(2);
		}
		CHECK_EQ(state, GUI_READY);
	}
	token = nav_prepare("hello0");
	CHECK(token != 0);
	if (token) {
		CHECK_EQ(nav_commit(token), 0);
		CHECK(on_top("launched"));
		CHECK_EQ(root_index(), 4);
		CHECK(!crown_turn(1, 4));
		CHECK_EQ(nav_leave(token), 0);
	}
	wait_still();
	CHECK(on_top("root"));
	CHECK_EQ(s_opens + s_backs, 4);

	/*
	 * hello3's second page over its home page: a turn is the second page's, which scrolls by a
	 * step once its animation is over; the home page below it does not move.
	 */
	click("hello3", "next");
	CHECK(on_top("app"));
	CHECK_EQ(pm_depth(), 1);
	{
		lv_obj_t *home = page_root(root_host(4));
		lv_obj_t *second = page_root(pm_settle());

		/* The tests' small display overflows the home page: the root's turn moved it */
		lv_obj_scroll_to_y(home, 0, LV_ANIM_OFF);
		CHECK_EQ(scroll_top(home), 0);
		CHECK(gui_crown_active(second) == second);
		CHECK(crown_turn(1, 4));
		run_for(CROWN_SCROLL_MS + 60);
		CHECK_EQ(scroll_top(second), 56);
		CHECK_EQ(scroll_top(home), 0);
	}
	CHECK_EQ(s_opens + s_backs, 4);

	/*
	 * hello3's pickers page, from the button that ends its second page: two Pickers, the hour
	 * the default and the only one focused. A turn is the hour's, which wraps below 00 to 23;
	 * the level and the second page below do not move.
	 */
	click("second page", "pickers");
	CHECK(on_top("app"));
	CHECK_EQ(pm_depth(), 2);
	{
		lv_obj_t *pickers = page_root(pm_settle());
		lv_obj_t *hour = pickers != NULL ? lv_obj_find_by_name(pickers, "hour") : NULL;
		lv_obj_t *level = pickers != NULL ? lv_obj_find_by_name(pickers, "level") : NULL;

		CHECK(hour != NULL && level != NULL);
		if (hour != NULL && level != NULL) {
			CHECK(gui_crown_active(pickers) == hour);
			CHECK(lv_obj_has_state(hour, LV_STATE_FOCUSED));
			CHECK(!lv_obj_has_state(level, LV_STATE_FOCUSED));
			CHECK_EQ(lv_roller_get_selected(hour), 0);
			CHECK(crown_turn(-1, -4));
			run_for(600);
			CHECK_EQ(lv_roller_get_selected(hour), 23);
			CHECK_EQ(lv_roller_get_selected(level), 0);
		}
	}
	CHECK_EQ(s_opens + s_backs, 4);
	pm_unwind();
	CHECK(on_top("root"));
	CHECK_EQ(pm_depth(), 0);
	gui_preload_release("S:apps/hello0/main.xml");

	/* Without ops, the layers on top take nothing */
	nav_menu_register(NULL);
	CHECK(!wm_input(&s_press));
	CHECK_EQ(s_opens + s_backs, 4);
}

/* Where a crown target is: a Scroll by its content, a Picker by its options */
static int32_t place(lv_obj_t *target)
{
	if (lv_obj_check_type(target, &lv_roller_class))
		return lv_obj_get_style_y(lv_obj_get_child(target, 0), LV_PART_MAIN);
	return lv_obj_get_scroll_top(target);
}

/* The target watched, where it was, and in how many frames and turns of the gui it was elsewhere */
static lv_obj_t *s_watched;
static int32_t s_place;
static unsigned s_moved;

static void look(void)
{
	s_moved += place(s_watched) != s_place;
}

static void watch(lv_obj_t *target)
{
	lv_obj_update_layout(target);
	s_watched = target;
	s_place = place(target);
	s_moved = 0;
	frame_hook = look;
}

static void look_for(uint32_t ms)
{
	for (uint32_t t = 0; t < ms; t += 5) {
		run_for(5);
		look();
	}
}

/*
 * What a finger does to the crown that presses it: a contact one way or the other, + and -, the key
 * down, P, and up, R, and 10 ms for each point. Alone; a contact or more before the key is seen,
 * also by a quarter of a second; while it is down, a whole detent and more too; as it lets go; and
 * all of it
 */
static const char *const s_fingers[] = {
	"P......R",
	"+...P....R",
	"+P..R",
	"+.+.+.P....R",
	"+.-.P....R",
	"+.+.-..P....R",
	"+...++.......................P...........R",
	"P.+.+.+.+.+.+.-.R",
	"P......R+",
	"P...R.+.+.+",
	"P....R...-.-......+",
	"+..+.P+.+.+.+.R.-.-",
	"-.P.+..+..+.R.+..+..-..-.-",
};

/* Each of them over the page of target, the first to the side of dir, the next to the other, and so
 * on. presses counts what the press does, which it does once, and target stays where it is in every
 * frame from the first contact until long after */
static void fingers(const char *where, lv_obj_t *target, const unsigned *presses, int dir)
{
	CHECK(target != NULL);
	if (target == NULL)
		return;
	crown_rests();
	watch(target);
	for (size_t i = 0; i < sizeof(s_fingers) / sizeof(s_fingers[0]); i++, dir = -dir) {
		unsigned before = *presses;

		s_moved = 0;
		for (const char *c = s_fingers[i]; *c; c++) {
			if (*c == '.') {
				look_for(10);
			} else if (*c == 'P') {
				wm_crown_key(true);
				CHECK(wm_input(&s_press));
				CHECK_EQ(*presses, before + 1);
			} else if (*c == 'R') {
				wm_crown_key(false);
			} else {
				CHECK(!crown_turn(0, *c == '+' ? dir : -dir));
			}
			look();
		}
		look_for(CROWN_RELEASE_MS + 2 * CROWN_HOLD_MS);
		if (s_moved != 0 || *presses != before + 1) {
			printf("  FAIL: %s, \"%s\" by %d: moved in %u frames, %u presses\n", where,
			       s_fingers[i], dir, s_moved, *presses - before);
			test_failures++;
			/* The next one from rest again */
			frame_hook = NULL;
			run_for(CROWN_SCROLL_MS + 600);
			watch(target);
		}
	}
	frame_hook = NULL;
}

/* A slow contact from rest moves a list by a quarter of its step, and back: late, but whole. And
 * what comes with a press right after a turn does not add to it */
static void slowly(lv_obj_t *list, const unsigned *presses)
{
	int32_t from = scroll_top(list);
	unsigned before = *presses;

	crown_rests();
	watch(list);
	CHECK(!crown_turn(0, 1));
	look_for(CROWN_HOLD_MS / 4);
	CHECK_EQ(s_moved, 0);
	frame_hook = NULL;
	run_for(CROWN_HOLD_MS + CROWN_SCROLL_MS + 300);
	CHECK_EQ(scroll_top(list), from + 14);
	CHECK(!crown_turn(0, -1));
	run_for(CROWN_HOLD_MS + CROWN_SCROLL_MS + 300);
	CHECK_EQ(scroll_top(list), from);

	CHECK(crown_turn(2, 8));
	run_for(20);
	wm_crown_key(true);
	CHECK(wm_input(&s_press));
	CHECK_EQ(*presses, before + 1);
	CHECK(!crown_turn(0, 1));
	run_for(40);
	wm_crown_key(false);
	CHECK(!crown_turn(0, 1));
	run_for(20);
	CHECK(!crown_turn(0, 1));
	run_for(CROWN_SCROLL_MS + 300);
	CHECK_EQ(scroll_top(list), from + 112);
	CHECK(crown_turn(-2, -8));
	run_for(CROWN_SCROLL_MS + 300);
	CHECK_EQ(scroll_top(list), from);
}

/* An overlay as the system's are: a press is its own, and a turn its view's */
static lv_obj_t *s_over_view;
static unsigned s_over_presses;

static bool over_input(const struct layer *layer, const struct wm_input *ev)
{
	(void)layer;
	if (ev->kind == WM_INPUT_CROWN_PRESS) {
		s_over_presses++;
		return true;
	}
	return gui_crown_turn(s_over_view, ev->steps, ev->phases);
}

/* On the strip as test_input_layers() leaves it, hello3 in the middle. The menu's ops are spies, so
 * that the page stays there to be looked at after the press */
void test_input_press(void)
{
	static const struct layer over = { .name = "over", .input = over_input };
	lv_obj_t *home = page_root(root_host(4));
	nav_token_t token;

	CHECK_EQ(root_index(), 4);
	CHECK(on_top("root"));
	s_opens = s_backs = 0;
	nav_menu_register(&s_ops);
	/* The indicator of a page that has come to show, and what else moves by itself */
	run_for(1600);

	fingers("the root", home, &s_opens, 1);
	CHECK_EQ(s_backs, 0);

	token = nav_prepare("hello3");
	CHECK(token != 0);
	if (token) {
		CHECK_EQ(nav_commit(token), 0);
		CHECK(on_top("launched"));
		fingers("a launched app", page_root(nav_host(token)), &s_backs, 1);
		CHECK_EQ(nav_leave(token), 0);
	}
	wait_still();
	CHECK(on_top("root"));

	click("hello3", "next");
	CHECK(on_top("app"));
	fingers("a nested list", page_root(pm_settle()), &s_backs, 1);
	fingers("a nested list", page_root(pm_settle()), &s_backs, -1);
	slowly(page_root(pm_settle()), &s_backs);

	s_over_view = page_root(pm_settle());
	CHECK_EQ(layer_push(&over), 0);
	fingers("an overlay", s_over_view, &s_over_presses, 1);
	layer_remove(&over);

	click("second page", "pickers");
	CHECK_EQ(pm_depth(), 2);
	fingers("a Picker", lv_obj_find_by_name(page_root(pm_settle()), "hour"), &s_backs, 1);

	pm_unwind();
	nav_menu_register(NULL);
	CHECK(on_top("root"));
	CHECK_EQ(pm_depth(), 0);
	crown_rests();
}
