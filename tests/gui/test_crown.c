// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * gui tests: the crown targets of a page the loader builds. The loader alone gives the focused
 * state in its trees, to the target the crown turns. A turn comes as the port fills it, steps
 * and phases of one motion at two resolutions: a Scroll moves by the phases and keeps a
 * fraction of a pixel for the next turn, a Picker by the steps, and each takes no notice of the
 * other. A row Scroll moves across; a Picker sends one value-changed event per change. A
 * finger's scroll chooses the target and ends its motion, a programmatic scroll does neither, and
 * a query chooses nothing. A hidden one gives way to the default, a component takes no target,
 * and the state goes with its tree. A Picker with a caption shows its options while it is the
 * target, and its value over the caption while it is not. The feedback of a turn goes to the
 * haptics service as haptics/play, one for each option of a Picker or mark of a Scroll that passes,
 * which a spy takes in the service's place. What a Scroll does past its ends is test_scroller.c's,
 * and how the options of a Picker move test_wheel.c's.
 */
#include "harness.h"

#include "datacenter/datacenter.h"
#include "datacenter/topics/haptics.h"
#include "gui/crown.h"
#include "gui/gui.h"
#include "loader/loader.h"
#include "loader/plan.h"
#include "loader/view.h"
#include "loader/wheel.h"
#include "osal/osal.h"
#include "screen/pointer.h"
#include "src/stdlib/builtin/lv_tlsf.h"
#include "text/text.h"

#include <stdio.h>
#include <string.h>

#define SCROLL	       "S:test/xml/crown_scroll.xml"
#define STEP	       "S:test/xml/crown_step.xml"
#define ROW	       "S:test/xml/crown_row.xml"
#define SNAP	       "S:test/xml/crown_snap.xml"
#define PICKERS	       "S:test/xml/crown_pickers.xml"
#define WRAP	       "S:test/xml/crown_wrap.xml"
#define ROOT	       "S:test/xml/crown_root.xml"
#define NONE	       "S:test/xml/crown_none.xml"
#define USE_CHILD      "S:test/xml/crown_use_child.xml"
#define USE_PARENT     "S:test/xml/crown_use_parent.xml"
#define HAPTIC_NONE    "S:test/xml/crown_haptic_none.xml"
#define HAPTIC_EVERY   "S:test/xml/crown_haptic_every.xml"
#define HAPTIC_PICKERS "S:test/xml/crown_haptic_pickers.xml"

static struct gui_pointer *s_pointer;
static lv_indev_t *s_indev;
static unsigned s_changes;
static uint32_t s_seen;
/* The animations LVGL has running while nothing of the crown's is in motion */
static uint16_t s_rest;

/* The action the Picker's onChange names: what it sees is the value after the turn, an
 * option's index or a range Picker's number */
static void crown_change(lv_event_t *e)
{
	int32_t value = 0;

	s_changes++;
	plan_picker_value(lv_event_get_target(e), &value);
	s_seen = value;
}

/* Let a motion of the crown, or a throw LVGL makes of a finger's scroll, end: the gui's turns
 * advance LVGL's animations, which run by a timer of their own, so go on until the count is
 * the one at rest again */
static void settle(void)
{
	unsigned t;

	for (t = 0; t < 60; t += 5) {
		osal_sleep_ms(5);
		gui_step();
	}
	for (; t < 3000 && lv_anim_count_running() > s_rest; t += 5) {
		osal_sleep_ms(5);
		gui_step();
	}
}

/* The crown a detent at a time, each at rest before the next: that brings a Picker's options one by
 * one */
static bool options_by(lv_obj_t *page, int detents)
{
	bool taken = true;

	for (int i = 0; i < LV_ABS(detents); i++) {
		taken = gui_crown_turn(page, detents > 0 ? 1 : -1, detents > 0 ? 4 : -4) && taken;
		settle();
	}
	return taken;
}

/* A child's start, in px from the start of its Scroll's content, whatever the scroll is */
static int32_t start_of(lv_obj_t *scroll, lv_obj_t *child)
{
	lv_area_t content, place;

	lv_obj_update_layout(scroll);
	lv_obj_get_content_coords(scroll, &content);
	lv_obj_get_coords(child, &place);
	return place.y1 - content.y1 + lv_obj_get_scroll_top(scroll);
}

static void center(lv_obj_t *obj, int32_t *x, int32_t *y)
{
	lv_area_t place;

	lv_obj_update_layout(obj);
	lv_obj_get_coords(obj, &place);
	*x = (place.x1 + place.x2) / 2;
	*y = (place.y1 + place.y2) / 2;
}

static void point(int32_t x, int32_t y, bool pressed)
{
	gui_pointer_report(s_pointer, x, y, pressed);
	lv_indev_read(s_indev);
}

/* A finger that goes down on obj and lifts at once: a tap */
static void tap(lv_obj_t *obj)
{
	int32_t x, y;

	center(obj, &x, &y);
	point(x, y, true);
	point(x, y, false);
}

/* A finger that goes down on obj, moves by (dx, dy) in ten steps of 10 ms, and lifts. The
 * move is read while the finger is down, or after it is lifted, as lift says */
static void drag(lv_obj_t *obj, int32_t dx, int32_t dy, bool lift)
{
	int32_t x, y;

	center(obj, &x, &y);
	point(x, y, true);
	for (int i = 1; i <= 10; i++) {
		osal_sleep_ms(10);
		point(x + dx * i / 10, y + dy * i / 10, true);
	}
	if (lift)
		point(x + dx, y + dy, false);
}

/* As test_transition.c: the same number of allocations, and no block of the tree left */
static void check_released(const lv_mem_monitor_t *before, const lv_mem_monitor_t *after)
{
	size_t split = lv_tlsf_block_size_min() + lv_tlsf_alloc_overhead();

	CHECK_EQ(after->used_cnt, before->used_cnt);
	CHECK(before->free_size < after->free_size + split);
}

static lv_mem_monitor_t memory(void)
{
	lv_mem_monitor_t m;

	lv_mem_monitor(&m);
	return m;
}

static lv_obj_t *build(const char *name, const char *path)
{
	CHECK_EQ(test_component(name, path), 0);
	return loader_create(lv_screen_active(), name);
}

static void drop(lv_obj_t *page, const char *name)
{
	lv_obj_delete(page);
	loader_component_drop(name);
}

static lv_obj_t *part(lv_obj_t *page, const char *id)
{
	return lv_obj_find_by_name(page, id);
}

/* How many objects of a tree LVGL would still give the focused state of a press */
static unsigned click_focusable(lv_obj_t *obj)
{
	unsigned n = lv_obj_is_click_focusable(obj) ? 1 : 0;

	for (uint32_t i = 0; i < lv_obj_get_child_count(obj); i++)
		n += click_focusable(lv_obj_get_child(obj, (int32_t)i));
	return n;
}

/* How many objects of a tree have the focused state */
static unsigned focused(lv_obj_t *obj)
{
	unsigned n = lv_obj_has_state(obj, LV_STATE_FOCUSED) ? 1 : 0;

	for (uint32_t i = 0; i < lv_obj_get_child_count(obj); i++)
		n += focused(lv_obj_get_child(obj, (int32_t)i));
	return n;
}

/* A Scroll's places once laid out: where it is, from the start of its content, and how far
 * the content goes on from there */
static int32_t top(lv_obj_t *scroll)
{
	lv_obj_update_layout(scroll);
	return lv_obj_get_scroll_top(scroll);
}

static int32_t left(lv_obj_t *scroll)
{
	lv_obj_update_layout(scroll);
	return lv_obj_get_scroll_left(scroll);
}

static int32_t bottom(lv_obj_t *scroll)
{
	lv_obj_update_layout(scroll);
	return lv_obj_get_scroll_bottom(scroll);
}

/* One vertical Scroll: the default target, the default step, one animation for quick turns,
 * a finger's scroll that ends the motion, and a Button's tap that changes nothing. The turns
 * come as the port fills them, a detent as (1, 4) */
static void check_scroll(void)
{
	lv_obj_t *page = build("t_crown_scroll", SCROLL), *list, *button;
	int32_t x, y, held;

	CHECK(page != NULL);
	if (!page) {
		loader_component_drop("t_crown_scroll");
		return;
	}
	list = part(page, "list");
	button = part(page, "open");
	CHECK(list != NULL && button != NULL);
	if (!list || !button) {
		drop(page, "t_crown_scroll");
		return;
	}
	CHECK(gui_crown_active(page) == list);
	CHECK(lv_obj_has_state(list, LV_STATE_FOCUSED));
	CHECK_EQ(focused(page), 1);
	CHECK_EQ(top(list), 0);

	/* One detent: 56 px down, nothing across */
	s_rest = lv_anim_count_running();
	CHECK(gui_crown_turn(page, 1, 4));
	CHECK_EQ(lv_anim_count_running(), s_rest + 1);
	settle();
	CHECK_EQ(top(list), 56);
	CHECK_EQ(left(list), 0);
	CHECK_EQ(lv_anim_count_running(), s_rest);
	/* Half a detent, as a crown with a phase axis sends it */
	CHECK(gui_crown_turn(page, 0, 2));
	settle();
	CHECK_EQ(top(list), 84);
	CHECK(gui_crown_turn(page, -1, -4));
	settle();
	CHECK_EQ(top(list), 28);
	/* Past the start, and back to it */
	CHECK(gui_crown_turn(page, -5, -20));
	settle();
	CHECK_EQ(top(list), 0);
	/* One phase is a quarter detent */
	CHECK(gui_crown_turn(page, 0, 1));
	settle();
	CHECK_EQ(top(list), 14);

	/* Two quick detents: one animation, retargeted, to twice the step from there */
	s_rest = lv_anim_count_running();
	CHECK(gui_crown_turn(page, 1, 4));
	CHECK_EQ(lv_anim_count_running(), s_rest + 1);
	CHECK(gui_crown_turn(page, 1, 4));
	CHECK_EQ(lv_anim_count_running(), s_rest + 1);
	settle();
	CHECK_EQ(top(list), 14 + 112);
	CHECK_EQ(lv_anim_count_running(), s_rest);
	/* A long way down comes to rest exactly at the end of the content */
	CHECK(gui_crown_turn(page, 100, 400));
	settle();
	CHECK_EQ(bottom(list), 0);
	held = top(list);
	CHECK(held > 0);
	CHECK(gui_crown_turn(page, 1, 4));
	settle();
	CHECK_EQ(top(list), held);
	CHECK(gui_crown_turn(page, -1, -4));
	settle();
	CHECK_EQ(top(list), held - 56);

	/* A finger's scroll takes over: the motion in flight ends at once, the scroll goes no
	 * further by itself, and the next turn starts from where the finger left it */
	drop(page, "t_crown_scroll");
	page = build("t_crown_scroll", SCROLL);
	CHECK(page != NULL);
	if (!page) {
		loader_component_drop("t_crown_scroll");
		return;
	}
	list = part(page, "list");
	button = part(page, "open");
	CHECK(list != NULL && button != NULL);
	if (!list || !button) {
		drop(page, "t_crown_scroll");
		return;
	}
	s_rest = lv_anim_count_running();
	CHECK(gui_crown_turn(page, 1, 4));
	CHECK_EQ(lv_anim_count_running(), s_rest + 1);
	/* The finger still down: the crown's animation is gone, and no throw has begun */
	drag(list, 0, -60, false);
	CHECK_EQ(lv_anim_count_running(), s_rest);
	CHECK(gui_crown_active(page) == list);
	center(list, &x, &y);
	point(x, y - 60, false);
	settle();
	held = top(list);
	CHECK(held > 0);
	settle();
	CHECK_EQ(top(list), held);
	CHECK(gui_crown_turn(page, 1, 4));
	settle();
	CHECK_EQ(top(list), held + 56);

	/* The Button is a child that takes clicks itself: its tap neither gives it the focused
	 * state nor takes the state from the Scroll, which stays the target */
	drag(list, 0, 400, true);
	settle();
	tap(button);
	CHECK_EQ(focused(page), 1);
	CHECK(lv_obj_has_state(list, LV_STATE_FOCUSED));
	CHECK(!lv_obj_has_state(button, LV_STATE_FOCUSED));
	CHECK(gui_crown_active(page) == list);
	drop(page, "t_crown_scroll");
}

/* A step of 30 px: the phases of a turn leave what is not a whole pixel for the next turn */
static void check_step(void)
{
	lv_obj_t *page = build("t_crown_step", STEP), *list;
	int32_t held;

	CHECK(page != NULL);
	if (!page) {
		loader_component_drop("t_crown_step");
		return;
	}
	list = part(page, "list");
	CHECK(list != NULL);
	if (!list) {
		drop(page, "t_crown_step");
		return;
	}
	/* Half a detent */
	CHECK(gui_crown_turn(page, 0, 2));
	settle();
	CHECK_EQ(top(list), 15);
	/* A quarter of a detent is 7.5 px, shown as 8, the half a pixel kept */
	CHECK(gui_crown_turn(page, 0, 1));
	settle();
	CHECK_EQ(top(list), 23);
	/* The kept half makes the next quarter whole: 15 px in all for the two */
	CHECK(gui_crown_turn(page, 0, 1));
	settle();
	CHECK_EQ(top(list), 30);
	/* Two detents and three phases, 11 phases in all: 82.5 px */
	CHECK(gui_crown_turn(page, 2, 11));
	settle();
	CHECK_EQ(top(list), 113);
	/* Detents against phases: two detents less a quarter, 7 phases back */
	CHECK(gui_crown_turn(page, -2, -7));
	settle();
	CHECK_EQ(top(list), 60);
	/* A turn past the start comes back to 0, and the next phase goes on from there */
	CHECK(gui_crown_turn(page, -3, -12));
	settle();
	CHECK_EQ(top(list), 0);
	CHECK(gui_crown_turn(page, 0, 1));
	settle();
	CHECK_EQ(top(list), 8);
	/* A long way down comes to rest exactly at the end of the content */
	CHECK(gui_crown_turn(page, 1000, 4000));
	settle();
	CHECK_EQ(bottom(list), 0);
	held = top(list);
	CHECK(held > 0);
	CHECK(gui_crown_turn(page, 10, 40));
	settle();
	CHECK_EQ(top(list), held);
	drop(page, "t_crown_step");
}

/* A Scroll laid out as a row: the crown moves its content across, and nothing down */
static void check_row(void)
{
	lv_obj_t *page = build("t_crown_row", ROW), *row;

	CHECK(page != NULL);
	if (!page) {
		loader_component_drop("t_crown_row");
		return;
	}
	row = part(page, "row");
	CHECK(row != NULL);
	if (!row) {
		drop(page, "t_crown_row");
		return;
	}
	CHECK(gui_crown_turn(page, 1, 4));
	settle();
	CHECK_EQ(left(row), 56);
	CHECK_EQ(top(row), 0);
	CHECK(gui_crown_turn(page, 2, 8));
	settle();
	CHECK_EQ(left(row), 168);
	CHECK_EQ(top(row), 0);
	CHECK(gui_crown_turn(page, -100, -400));
	settle();
	CHECK_EQ(left(row), 0);
	CHECK_EQ(top(row), 0);
	drop(page, "t_crown_row");
}

/* An item snap: a child a detent, each its own height, to the start of the viewport, and the
 * nearest one there once the turn is over. The turns come as the port fills them */
static void check_snap(void)
{
	lv_obj_t *page = build("t_crown_snap", SNAP), *list, *item[10];
	int32_t most;

	CHECK(page != NULL);
	if (!page) {
		loader_component_drop("t_crown_snap");
		return;
	}
	list = part(page, "list");
	CHECK(list != NULL);
	if (!list) {
		drop(page, "t_crown_snap");
		return;
	}
	CHECK_EQ(lv_obj_get_child_count(list), 10);
	for (unsigned i = 0; i < 10; i++)
		item[i] = lv_obj_get_child(list, (int32_t)i);
	CHECK_EQ(top(list), 0);
	CHECK_EQ(top(list), start_of(list, item[0]));
	CHECK(gui_crown_turn(page, 1, 4));
	settle();
	CHECK_EQ(top(list), 30);
	CHECK_EQ(top(list), start_of(list, item[1]));
	CHECK(gui_crown_turn(page, 1, 4));
	settle();
	CHECK_EQ(top(list), 80);
	CHECK_EQ(top(list), start_of(list, item[2]));
	/* Three quarters of the way: on to the nearest */
	CHECK(gui_crown_turn(page, 0, 3));
	settle();
	CHECK_EQ(top(list), 120);
	CHECK_EQ(top(list), start_of(list, item[3]));
	/* Back: the item nearest the start of the viewport is the one to count from */
	CHECK(gui_crown_turn(page, -1, -4));
	settle();
	CHECK_EQ(top(list), start_of(list, item[2]));
	CHECK(gui_crown_turn(page, -2, -8));
	settle();
	CHECK_EQ(top(list), 0);
	/* A quarter of the way: back, and so from past the start */
	CHECK(gui_crown_turn(page, 0, 1));
	settle();
	CHECK_EQ(top(list), 0);
	CHECK(gui_crown_turn(page, -1, -4));
	settle();
	CHECK_EQ(top(list), 0);
	/* Far on: the last items start beyond what the content allows, so the scroll comes to rest
	 * at its end */
	CHECK(gui_crown_turn(page, 50, 200));
	settle();
	CHECK_EQ(bottom(list), 0);
	most = top(list);
	CHECK(most > 0);
	CHECK(most < start_of(list, item[9]));
	CHECK(gui_crown_turn(page, 1, 4));
	settle();
	CHECK_EQ(top(list), most);
	/* Back from the end: the item nearest the start of the viewport is the one to count
	 * from, so a long way back reaches the first */
	CHECK(gui_crown_turn(page, -50, -200));
	settle();
	CHECK_EQ(top(list), 0);
	drop(page, "t_crown_snap");
}

/* Steps and phases are one turn at two resolutions, not two turns. Each pair here says one
 * distance by its steps and another by its phases, and each kind of target goes by the one it
 * uses: both kinds by the phases, taking no notice of the steps */
static void check_pairing(void)
{
	lv_obj_t *page = build("t_crown_scroll", SCROLL), *list, *item[10], *p2;

	CHECK(page != NULL);
	if (!page) {
		loader_component_drop("t_crown_scroll");
		return;
	}
	list = part(page, "list");
	CHECK(list != NULL);
	if (list) {
		/* Three detents of steps with one detent of phases: one detent. A Scroll goes by
		 * the phases, so the steps add nothing */
		CHECK(gui_crown_turn(page, 3, 4));
		settle();
		CHECK_EQ(top(list), 56);
		/* A detent of phases with no steps: one detent all the same */
		CHECK(gui_crown_turn(page, 0, 4));
		settle();
		CHECK_EQ(top(list), 112);
	}
	drop(page, "t_crown_scroll");

	page = build("t_crown_snap", SNAP);
	CHECK(page != NULL);
	if (!page) {
		loader_component_drop("t_crown_snap");
		return;
	}
	list = part(page, "list");
	CHECK(list != NULL);
	if (!list) {
		drop(page, "t_crown_snap");
		return;
	}
	CHECK_EQ(lv_obj_get_child_count(list), 10);
	for (unsigned i = 0; i < 10; i++)
		item[i] = lv_obj_get_child(list, (int32_t)i);
	/* So does an item snap: one child with no steps behind it */
	CHECK(gui_crown_turn(page, 0, 4));
	settle();
	CHECK_EQ(top(list), start_of(list, item[1]));
	/* One child with steps that say three */
	CHECK(gui_crown_turn(page, 3, 4));
	settle();
	CHECK_EQ(top(list), start_of(list, item[2]));
	/* A detent of steps with no phases: no child, and the turn is still taken */
	CHECK(gui_crown_turn(page, 1, 0));
	settle();
	CHECK_EQ(top(list), start_of(list, item[2]));
	drop(page, "t_crown_snap");

	page = build("t_crown_pickers", PICKERS);
	CHECK(page != NULL);
	if (!page) {
		loader_component_drop("t_crown_pickers");
		return;
	}
	p2 = part(page, "p2");
	CHECK(p2 != NULL);
	if (p2) {
		s_changes = 0;
		/* A Picker goes by the phases: a detent of them is an option, with no steps */
		CHECK(gui_crown_turn(page, 0, 4));
		settle();
		CHECK_EQ(lv_roller_get_selected(p2), 1);
		CHECK_EQ(s_changes, 1);
		/* Steps with no phases: no option, no event, and the turn is still taken */
		CHECK(gui_crown_turn(page, 2, 0));
		settle();
		CHECK_EQ(lv_roller_get_selected(p2), 1);
		CHECK_EQ(s_changes, 1);
	}
	drop(page, "t_crown_pickers");
}

/* A handler of a press on one target that scrolls another, as a page's code might: the
 * Scroll goes back by 20 px while the device's read of the press is still going on */
static void press_scroll(lv_event_t *e)
{
	lv_obj_t *list = lv_event_get_user_data(e);

	lv_obj_scroll_to_y(list, lv_obj_get_scroll_top(list) - 20, LV_ANIM_OFF);
}

/* Three Pickers and a Scroll: the default Picker is the one in use, a turn moves it alone
 * and tells of each change once, a touch chooses another, a programmatic scroll chooses
 * nothing and ends no motion, a query chooses nothing, and the motion of a turn on the
 * Scroll runs its course until a finger's scroll ends it */
static void check_pickers(void)
{
	lv_obj_t *page = build("t_crown_pickers", PICKERS), *p1, *p2, *p3, *list;
	int32_t held;
	uint16_t mine;

	CHECK(page != NULL);
	if (!page) {
		loader_component_drop("t_crown_pickers");
		return;
	}
	p1 = part(page, "p1");
	p2 = part(page, "p2");
	p3 = part(page, "p3");
	list = part(page, "list");
	CHECK(p1 && p2 && p3 && list);
	if (!(p1 && p2 && p3 && list)) {
		drop(page, "t_crown_pickers");
		return;
	}
	CHECK(gui_crown_active(page) == p2);
	CHECK(lv_obj_has_state(p2, LV_STATE_FOCUSED));
	CHECK_EQ(focused(page), 1);

	/* A programmatic scroll of the Scroll is no finger's. Every scroll begins with
	 * LV_EVENT_SCROLL_BEGIN, LV_ANIM_OFF included, so the event alone says nothing; the
	 * input device does, and between two of its reads LVGL has no active one. The default
	 * stays the one in use, with the focused state */
	lv_obj_scroll_to_y(list, 20, LV_ANIM_OFF);
	CHECK_EQ(top(list), 20);
	CHECK(gui_crown_active(page) == p2);
	CHECK(lv_obj_has_state(p2, LV_STATE_FOCUSED));
	CHECK(!lv_obj_has_state(list, LV_STATE_FOCUSED));
	CHECK_EQ(focused(page), 1);
	lv_obj_scroll_to_y(list, 0, LV_ANIM_OFF);
	CHECK_EQ(top(list), 0);
	CHECK(gui_crown_active(page) == p2);

	s_changes = 0;
	/* Two detents, each at rest before the next: two options, an event each, which reaches the
	 * action with the value it brings */
	CHECK(options_by(page, 2));
	CHECK_EQ(lv_roller_get_selected(p2), 2);
	CHECK_EQ(s_changes, 2);
	CHECK_EQ(s_seen, 2);
	CHECK_EQ(lv_roller_get_selected(p1), 0);
	CHECK_EQ(lv_roller_get_selected(p3), 0);
	CHECK(gui_crown_active(page) == p2);
	/* Past the last option: the last, told once */
	CHECK(gui_crown_turn(page, 10, 40));
	settle();
	CHECK_EQ(lv_roller_get_selected(p2), 4);
	CHECK(s_changes >= 3 && s_changes <= 4);
	CHECK_EQ(s_seen, 4);
	/* At the end: a turn taken, nothing changes, nothing told */
	s_changes = 0;
	CHECK(gui_crown_turn(page, 1, 4));
	settle();
	CHECK(gui_crown_turn(page, 2, 8));
	settle();
	CHECK_EQ(s_changes, 0);
	CHECK_EQ(lv_roller_get_selected(p2), 4);
	CHECK(gui_crown_turn(page, -10, -40));
	settle();
	CHECK_EQ(lv_roller_get_selected(p2), 0);
	CHECK_EQ(s_seen, 0);
	s_changes = 0;
	CHECK(options_by(page, -1));
	CHECK_EQ(s_changes, 0);
	CHECK_EQ(lv_roller_get_selected(p2), 0);

	/* A tap on the third Picker makes it the one in use: the state moves, and a turn
	 * moves it alone */
	tap(p3);
	CHECK(gui_crown_active(page) == p3);
	CHECK_EQ(focused(page), 1);
	CHECK(lv_obj_has_state(p3, LV_STATE_FOCUSED));
	CHECK(!lv_obj_has_state(p2, LV_STATE_FOCUSED));
	CHECK(options_by(page, 1));
	CHECK_EQ(lv_roller_get_selected(p3), 1);
	CHECK_EQ(lv_roller_get_selected(p2), 0);
	CHECK_EQ(s_changes, 0);

	/* A finger's scroll of the Scroll makes it the one in use */
	drag(list, 0, -30, true);
	settle();
	CHECK(gui_crown_active(page) == list);
	CHECK_EQ(focused(page), 1);
	CHECK(lv_obj_has_state(list, LV_STATE_FOCUSED));
	CHECK(!lv_obj_has_state(p3, LV_STATE_FOCUSED));
	CHECK_EQ(lv_anim_count_running(), s_rest);
	held = top(list);

	/* What a programmatic scroll sets in motion by itself: no finger's, it chooses nothing,
	 * but it may not be without animation, such as a style's transition. Measured, to tell a
	 * motion of the crown's from it below */
	lv_obj_scroll_to_y(list, held + 20, LV_ANIM_OFF);
	mine = lv_anim_count_running() - s_rest;
	CHECK_EQ(top(list), held + 20);
	CHECK(gui_crown_active(page) == list);
	lv_obj_scroll_to_y(list, held, LV_ANIM_OFF);
	settle();
	CHECK_EQ(lv_anim_count_running(), s_rest);
	CHECK_EQ(top(list), held);

	/* A turn sets the Scroll in motion, and a programmatic scroll meanwhile is no finger's
	 * either: the device is the one still in use after the drag, but no read of it is going
	 * on, so the motion in flight goes on, and the scroll arrives where the turn sends it */
	CHECK(gui_crown_turn(page, 1, 4));
	CHECK_EQ(lv_anim_count_running(), s_rest + 1);
	lv_obj_scroll_to_y(list, held + 20, LV_ANIM_OFF);
	CHECK_EQ(top(list), held + 20);
	CHECK_EQ(lv_anim_count_running(), s_rest + 1 + mine);
	CHECK(gui_crown_active(page) == list);
	CHECK(lv_obj_has_state(list, LV_STATE_FOCUSED));
	CHECK_EQ(focused(page), 1);
	settle();
	CHECK_EQ(lv_anim_count_running(), s_rest);
	CHECK_EQ(top(list), held + 56);

	/* A programmatic scroll from within a read of the device: the device is the active one
	 * then, but the press that began the read left it scrolling nothing, so the Scroll the
	 * handler moves is no finger's. The Picker pressed stays the one in use */
	lv_obj_add_event_cb(p1, press_scroll, LV_EVENT_PRESSED, list);
	tap(p1);
	lv_obj_remove_event_cb_with_user_data(p1, press_scroll, list);
	CHECK_EQ(top(list), held + 36);
	CHECK(gui_crown_active(page) == p1);
	CHECK(lv_obj_has_state(p1, LV_STATE_FOCUSED));
	CHECK(!lv_obj_has_state(list, LV_STATE_FOCUSED));
	CHECK_EQ(focused(page), 1);
	settle();
	CHECK_EQ(lv_anim_count_running(), s_rest);

	/* A hidden target in use gives way to the default when that is shown, but a query only
	 * says which one a turn would move: p3 stays the one in use, with the focused state, and
	 * shown again before any turn it is still the one a turn would move. Only the turn
	 * makes the default the one in use */
	tap(p3);
	CHECK(gui_crown_active(page) == p3);
	lv_obj_set_hidden(p3, true);
	CHECK(gui_crown_active(page) == p2);
	CHECK(lv_obj_has_state(p3, LV_STATE_FOCUSED));
	CHECK(!lv_obj_has_state(p2, LV_STATE_FOCUSED));
	CHECK_EQ(focused(page), 1);
	lv_obj_set_hidden(p3, false);
	CHECK(gui_crown_active(page) == p3);
	CHECK(lv_obj_has_state(p3, LV_STATE_FOCUSED));
	CHECK(!lv_obj_has_state(p2, LV_STATE_FOCUSED));
	lv_obj_set_hidden(p3, true);
	CHECK(options_by(page, 1));
	CHECK(gui_crown_active(page) == p2);
	CHECK(lv_obj_has_state(p2, LV_STATE_FOCUSED));
	CHECK(!lv_obj_has_state(p3, LV_STATE_FOCUSED));
	CHECK_EQ(lv_roller_get_selected(p3), 1);
	CHECK_EQ(lv_roller_get_selected(p2), 1);
	/* The default hidden too: no target takes a turn */
	lv_obj_set_hidden(p2, true);
	CHECK(!gui_crown_turn(page, 1, 4));
	CHECK(gui_crown_active(page) == NULL);
	CHECK_EQ(lv_roller_get_selected(p2), 1);
	lv_obj_set_hidden(p2, false);
	CHECK(options_by(page, 1));
	CHECK(gui_crown_active(page) == p2);
	CHECK_EQ(lv_roller_get_selected(p2), 2);
	drop(page, "t_crown_pickers");
}

/* No target, a tree the loader did not build, and a part of a page: no turn, no target.
 * A component with a target in it fails the Use of it cleanly. */
static void check_none(void)
{
	lv_obj_t *page = build("t_crown_none", NONE), *label, *plain;
	int32_t children;

	CHECK(page != NULL);
	if (!page) {
		loader_component_drop("t_crown_none");
		return;
	}
	label = part(page, "plain");
	CHECK(label != NULL);
	CHECK(!gui_crown_turn(page, 1, 4));
	CHECK(gui_crown_active(page) == NULL);
	if (label) {
		CHECK(!gui_crown_turn(label, 1, 4));
		CHECK(gui_crown_active(label) == NULL);
	}
	drop(page, "t_crown_none");
	CHECK(!gui_crown_turn(NULL, 1, 4));
	CHECK(gui_crown_active(NULL) == NULL);

	plain = lv_obj_create(NULL);
	CHECK(!gui_crown_turn(plain, 1, 4));
	CHECK(gui_crown_active(plain) == NULL);
	lv_obj_delete(plain);

	children = lv_obj_get_child_count(lv_screen_active());
	CHECK_EQ(test_component("t_crown_use_child", USE_CHILD), 0);
	CHECK_EQ(test_component("t_crown_use_parent", USE_PARENT), 0);
	CHECK(plan_find("t_crown_use_child") != NULL);
	CHECK(plan_find("t_crown_use_parent") != NULL);
	CHECK(loader_create(lv_screen_active(), "t_crown_use_parent") == NULL);
	CHECK_EQ((int32_t)lv_obj_get_child_count(lv_screen_active()), children);
	loader_component_drop("t_crown_use_parent");
	CHECK(plan_find("t_crown_use_parent") == NULL);
	/* The child was held for its parent's Use alone */
	loader_component_drop("t_crown_use_child");
	CHECK(plan_find("t_crown_use_child") == NULL);
}

/* ------------------------------------------------------------------ haptics */

/* The haptics service's place in these tests: every haptics/play the loader sends, as the
 * service has it on the gui's executor, with when it was sent and when the turn that sent it
 * was made. The spy answers at once, as the service does once a pulse starts */
#define PLAYS_MAX 64

static struct {
	char pattern[PLAYS_MAX][8];
	uint32_t at_ms[PLAYS_MAX];
	uint32_t from_ms[PLAYS_MAX];
	uint32_t to_ms[PLAYS_MAX];
	unsigned int count;
} s_play;
static uint32_t s_turn_from, s_turn_to;

static void on_play(dc_call_t call, const void *args, void *user)
{
	const struct dc_haptics_play *a = args;
	unsigned int i = s_play.count++;

	(void)user;
	if (i < PLAYS_MAX) {
		/* The pattern is a name within the array, and a short one */
		CHECK(memchr(a->pattern, 0, sizeof(a->pattern)) != NULL);
		if (memchr(a->pattern, 0, sizeof(a->pattern)))
			strcpy(s_play.pattern[i], a->pattern);
		s_play.at_ms[i] = a->at_ms;
		s_play.from_ms[i] = s_turn_from;
		s_play.to_ms[i] = s_turn_to;
	}
	dc_reply(call, DC_OK, NULL);
}

/* One turn as the port sends it, with the commands it sent delivered to the spy before it
 * returns */
static bool turned(lv_obj_t *page, int steps, int phases)
{
	bool taken;

	s_turn_from = osal_time_ms();
	taken = gui_crown_turn(page, steps, phases);
	s_turn_to = osal_time_ms();
	dc_exec_run(gui_dc_exec());
	return taken;
}

/* Detents of a Picker, each at rest before the next: its pulses come as its options pass */
static bool wheeled(lv_obj_t *page, int detents)
{
	bool taken;

	s_turn_from = osal_time_ms();
	s_turn_to = UINT32_MAX;
	taken = options_by(page, detents);
	dc_exec_run(gui_dc_exec());
	return taken;
}

/* The commands the turns since the last look sent are exactly the patterns named, in order
 * and none besides: space-separated, and none at all is the empty list. Each was sent while
 * the turn that sent it was being made. A mismatch says the line of the look and what came */
static void played_at(const char *want, int line)
{
	unsigned int n = 0;
	const char *p = want;
	bool wrong = false;

	while (*p && n < PLAYS_MAX) {
		size_t len = strcspn(p, " ");
		char pattern[8];

		CHECK(len < sizeof(pattern));
		if (len >= sizeof(pattern))
			break;
		memcpy(pattern, p, len);
		pattern[len] = '\0';
		CHECK(n < s_play.count);
		if (n >= s_play.count) {
			wrong = true;
			break;
		}
		if (strcmp(s_play.pattern[n], pattern) != 0)
			wrong = true;
		CHECK_STR(s_play.pattern[n], pattern);
		CHECK(s_play.from_ms[n] <= s_play.at_ms[n]);
		CHECK(s_play.at_ms[n] <= s_play.to_ms[n]);
		n++;
		p += len;
		if (*p)
			p++;
	}
	if (wrong || n != s_play.count) {
		printf("  haptics/play from line %d: want \"%s\", got", line, want);
		for (unsigned int i = 0; i < s_play.count && i < PLAYS_MAX; i++)
			printf(" \"%s\"", s_play.pattern[i]);
		printf("\n");
	}
	CHECK_EQ(s_play.count, n);
	s_play.count = 0;
}

#define played(want) played_at((want), __LINE__)

unsigned test_pulses(uint32_t *at_ms, bool *edge, unsigned most)
{
	unsigned n = LV_MIN(LV_MIN(s_play.count, PLAYS_MAX), most);

	memcpy(at_ms, s_play.at_ms, n * sizeof(*at_ms));
	for (unsigned i = 0; edge && i < n; i++)
		edge[i] = !strcmp(s_play.pattern[i], "edge");
	s_play.count = 0;
	return n;
}

/* What came since the last look is not looked at: a new page, a new count */
static void forget_plays(void)
{
	s_play.count = 0;
}

/* The page of wrapping Pickers, as check_wrap builds it: defined below, turned here too */
static lv_obj_t *build_wrap(void);

/* A turn of a Scroll, whose pulses come as its content moves: all of them, until it rests */
static bool scrolled(lv_obj_t *page, int phases)
{
	bool taken;

	s_turn_from = osal_time_ms();
	s_turn_to = s_turn_from + 5000;
	taken = gui_crown_turn(page, phases / 4, phases);
	settle();
	dc_exec_run(gui_dc_exec());
	return taken;
}

/* A long way was felt: last the end, and before it detents, no two closer than a motor can tell
 * apart, and none so close to the end that its pulse would be lost */
static void played_to_end_at(int line)
{
	unsigned int n = LV_MIN(s_play.count, PLAYS_MAX);
	bool right = n > 0 && !strcmp(s_play.pattern[n - 1], "edge");

	for (unsigned int i = 0; i + 1 < n; i++)
		right = right && !strcmp(s_play.pattern[i], "detent") &&
			s_play.at_ms[i + 1] - s_play.at_ms[i] >= CONFIG_JANUS_GUI_TICK_GAP_MS;
	if (!right)
		printf("  haptics/play from line %d: %u, not detents and then an edge\n", line,
		       s_play.count);
	CHECK(right);
	s_play.count = 0;
}

#define played_to_end() played_to_end_at(__LINE__)

/* The feedback of a turn, as docs/architecture/input.md has it. A Picker sends one haptics/play for
 * each option that comes to the middle, a wrapping one never reaches an end, and an end turned into
 * feels an edge once, until the options move. A Scroll sends one for each detent its content moves,
 * or each child of an item snap, halfway through it, and one as a turn of a whole detent at least
 * runs into an end, once until the content has moved away again. A target with crownHaptic="none"
 * sends none. crownHapticEvery makes one detent pulse of so many marks. Every command is released
 * with its reply, and a page that sent some gives its memory back */
static void check_haptics(void)
{
	lv_obj_t *page, *list, *many, *minutes;
	lv_mem_monitor_t before, after;
	size_t heap;

	/* Until here no handler of haptics/play was registered: every turn of the checks before
	 * found no service, as a system without one, and came to nothing. From here the spy takes
	 * the service's place: whatever turns a target, its haptics/play is answered, and
	 * released */
	CHECK_EQ(dc_command_handle(&dc_haptics_play, gui_dc_exec(), on_play, NULL), DC_OK);
	forget_plays();

	/* A plain Scroll, a detent a pulse */
	page = build("t_crown_scroll", SCROLL);
	CHECK(page != NULL);
	if (!page) {
		loader_component_drop("t_crown_scroll");
		return;
	}
	list = part(page, "list");
	CHECK(list != NULL);
	if (!list) {
		drop(page, "t_crown_scroll");
		return;
	}
	/* A bounce at the start: a phase past it and one back are not felt */
	CHECK(scrolled(page, -1));
	CHECK(scrolled(page, 1));
	played("");
	CHECK_EQ(top(list), 14);
	/* Four phases make a detent, felt once */
	CHECK(scrolled(page, 1));
	CHECK(scrolled(page, 1));
	CHECK(scrolled(page, 1));
	played("detent");
	CHECK(scrolled(page, 4));
	played("detent");
	/* As far as it goes and past it: the end is felt last, and once */
	CHECK(scrolled(page, 400));
	played_to_end();
	CHECK(scrolled(page, 4));
	played("");
	/* A turn that moves clears the end: a detent, and the end is felt again once passed */
	CHECK(scrolled(page, -4));
	played("detent");
	CHECK(scrolled(page, 4));
	played("detent");
	CHECK(scrolled(page, 4));
	played("edge");
	/* Less than a detent away and back is nothing */
	CHECK(scrolled(page, -1));
	CHECK(scrolled(page, 1));
	played("");
	/* The start is an end too, in the other direction */
	CHECK(scrolled(page, -400));
	played_to_end();
	CHECK(scrolled(page, -4));
	played("");
	drop(page, "t_crown_scroll");

	/* An item snap has a mark halfway to each child */
	page = build("t_crown_snap", SNAP);
	CHECK(page != NULL);
	if (!page) {
		loader_component_drop("t_crown_snap");
		return;
	}
	CHECK(scrolled(page, 4));
	played("detent");
	CHECK(scrolled(page, 3));
	played("detent");
	/* A quarter of the way and back */
	CHECK(scrolled(page, 1));
	played("");
	CHECK(scrolled(page, 200));
	played_to_end();
	CHECK(scrolled(page, 4));
	played("");
	CHECK(scrolled(page, -200));
	played_to_end();
	CHECK(scrolled(page, -4));
	played("");
	drop(page, "t_crown_snap");

	/* Each option of a Picker is felt as it comes to the middle, and its ends once, whatever
	 * is turned into them until it moves */
	page = build("t_crown_pickers", PICKERS);
	CHECK(page != NULL);
	if (!page) {
		loader_component_drop("t_crown_pickers");
		return;
	}
	CHECK(gui_crown_active(page) == part(page, "p2"));
	CHECK(wheeled(page, 4));
	played("detent detent detent detent");
	CHECK(wheeled(page, 1));
	played("edge");
	CHECK(wheeled(page, 2));
	played("");
	CHECK(wheeled(page, -4));
	played("detent detent detent detent");
	CHECK(wheeled(page, -1));
	played("edge");
	CHECK(wheeled(page, -1));
	played("");
	drop(page, "t_crown_pickers");

	/* A wrapping Picker has no ends: round the last and the first is a detent as any other */
	page = build_wrap();
	CHECK(page != NULL);
	if (!page) {
		loader_component_drop("t_crown_wrap");
		return;
	}
	minutes = part(page, "minutes");
	CHECK(minutes != NULL);
	if (minutes) {
		wheel_show(minutes, 58);
		CHECK(wheeled(page, 3));
		played("detent detent detent");
		wheel_show(minutes, 0);
		CHECK(wheeled(page, -1));
		played("detent");
		wheel_show(minutes, 59);
		CHECK(wheeled(page, 1));
		played("detent");
	}
	drop(page, "t_crown_wrap");

	/* Feedback off: nothing is felt, moving or at an end */
	page = build("t_crown_haptic_none", HAPTIC_NONE);
	CHECK(page != NULL);
	if (!page) {
		loader_component_drop("t_crown_haptic_none");
		return;
	}
	CHECK(scrolled(page, 4));
	CHECK(scrolled(page, 400));
	CHECK(scrolled(page, 4));
	CHECK(scrolled(page, -4));
	CHECK(scrolled(page, -400));
	CHECK(scrolled(page, -4));
	played("");
	drop(page, "t_crown_haptic_none");

	/* A pulse in each third detent of the content, whichever way it passes it, and an end is an
	 * edge whatever the count */
	page = build("t_crown_haptic_every", HAPTIC_EVERY);
	CHECK(page != NULL);
	if (!page) {
		loader_component_drop("t_crown_haptic_every");
		return;
	}
	CHECK(scrolled(page, 4));
	CHECK(scrolled(page, 4));
	played("");
	CHECK(scrolled(page, 4));
	played("detent");
	CHECK(scrolled(page, 4));
	CHECK(scrolled(page, -4));
	played("");
	CHECK(scrolled(page, -4));
	played("detent");
	CHECK(scrolled(page, 400));
	CHECK(s_play.count > 0 && !strcmp(s_play.pattern[s_play.count - 1], "edge"));
	forget_plays();
	/* From an end the count starts over */
	CHECK(scrolled(page, -4));
	CHECK(scrolled(page, -4));
	played("");
	CHECK(scrolled(page, -4));
	played("detent");
	drop(page, "t_crown_haptic_every");

	/* A Scroll whose content does not overflow is at both ends: each is an edge once, and the
	 * content comes back. LVGL may report the bottom as negative then, which is no room all the
	 * same */
	page = build("t_crown_haptic_every", HAPTIC_EVERY);
	CHECK(page != NULL);
	if (!page) {
		loader_component_drop("t_crown_haptic_every");
		return;
	}
	list = part(page, "list");
	CHECK(list != NULL);
	if (!list) {
		drop(page, "t_crown_haptic_every");
		return;
	}
	for (uint32_t i = 0; i < lv_obj_get_child_count(list); i++)
		lv_obj_set_hidden(lv_obj_get_child(list, (int32_t)i), true);
	lv_obj_update_layout(list);
	CHECK(lv_obj_get_scroll_top(list) + lv_obj_get_scroll_bottom(list) <= 0);
	CHECK(scrolled(page, 4));
	played("edge");
	CHECK_EQ(lv_obj_get_scroll_top(list), 0);
	CHECK(scrolled(page, 4));
	played("");
	CHECK(scrolled(page, -4));
	played("edge");
	CHECK(scrolled(page, -4));
	played("");
	CHECK_EQ(lv_obj_get_scroll_top(list), 0);
	drop(page, "t_crown_haptic_every");

	/* A Picker's marks are its options, every fourth of them here: of five, the first and the
	 * last. An end is felt once, whatever has been counted */
	page = build("t_crown_haptic_pickers", HAPTIC_PICKERS);
	CHECK(page != NULL);
	if (!page) {
		loader_component_drop("t_crown_haptic_pickers");
		return;
	}
	list = part(page, "list");
	many = part(page, "many");
	CHECK(list != NULL && many != NULL);
	if (!list || !many) {
		drop(page, "t_crown_haptic_pickers");
		return;
	}
	CHECK(gui_crown_active(page) == many);
	wheel_show(many, 2);
	CHECK(wheeled(page, 1));
	played("");
	CHECK(wheeled(page, 1));
	played("detent");
	CHECK(wheeled(page, 1));
	played("edge");
	CHECK(wheeled(page, 2));
	played("");
	CHECK(wheeled(page, -1));
	played("detent");
	CHECK(wheeled(page, -3));
	played("");
	CHECK(wheeled(page, -1));
	played("edge");
	CHECK(wheeled(page, 3));
	played("");
	CHECK(wheeled(page, 1));
	played("detent");
	/* Two options: a detent, the end, and nothing until a turn moves back */
	tap(part(page, "pair"));
	CHECK(gui_crown_active(page) == part(page, "pair"));
	CHECK(wheeled(page, 1));
	played("detent");
	CHECK(wheeled(page, 1));
	played("edge");
	CHECK(wheeled(page, 1));
	played("");
	CHECK(wheeled(page, -1));
	played("detent");
	CHECK(wheeled(page, -1));
	played("edge");
	CHECK(wheeled(page, -1));
	played("");
	/* One option, wrapping: every turn ends where it began, which is no end */
	tap(part(page, "one"));
	CHECK(gui_crown_active(page) == part(page, "one"));
	CHECK(wheeled(page, 1));
	CHECK(wheeled(page, -1));
	CHECK(turned(page, 5, 20));
	played("");
	drop(page, "t_crown_haptic_pickers");

	/* The marks of a target are its own: the Scroll in use, hidden, gives way to the default,
	 * which is felt at its fourth option */
	page = build("t_crown_haptic_pickers", HAPTIC_PICKERS);
	CHECK(page != NULL);
	if (!page) {
		loader_component_drop("t_crown_haptic_pickers");
		return;
	}
	list = part(page, "list");
	many = part(page, "many");
	CHECK(list != NULL && many != NULL);
	if (!list || !many) {
		drop(page, "t_crown_haptic_pickers");
		return;
	}
	drag(list, 0, -30, true);
	settle();
	CHECK(gui_crown_active(page) == list);
	dc_exec_run(gui_dc_exec());
	forget_plays();
	/* Three detents, whatever the finger has moved it */
	CHECK(scrolled(page, 12));
	played("");
	lv_obj_set_hidden(list, true);
	CHECK(wheeled(page, 1));
	CHECK(gui_crown_active(page) == many);
	played("");
	CHECK(wheeled(page, 3));
	played("detent");
	drop(page, "t_crown_haptic_pickers");

	/* Every command is released with its reply, and a page that sent some gives its memory
	 * back as one that sent none does: ten pages, each turned a way and left in motion, leave
	 * the memory as the one before them left it */
	page = build("t_crown_scroll", SCROLL);
	CHECK(page != NULL);
	if (page) {
		drop(page, "t_crown_scroll");
		settle();
		before = memory();
		heap = osal_heap_used();
		forget_plays();
		for (unsigned i = 0; i < 10; i++) {
			page = build("t_crown_scroll", SCROLL);
			if (!page)
				break;
			CHECK(scrolled(page, 8));
			CHECK(turned(page, 100, 400));
			drop(page, "t_crown_scroll");
		}
		settle();
		after = memory();
		check_released(&before, &after);
		CHECK_EQ(osal_heap_used(), heap);
		CHECK(s_play.count >= 10);
		forget_plays();
	}
}

/* The root of a page as the target; a tree deleted while a turn is in motion, twenty times
 * over, giving its memory back; and a build cancelled once its root has a target */
/* Cancel a build once its root is there: the plan prepares first, for as many turns as that
 * takes, so step until the root is, then once more among the elements, and cancel */
static void cancel_after_root(const char *name)
{
	lv_obj_t *scr = lv_screen_active();
	int32_t children = (int32_t)lv_obj_get_child_count(scr);
	struct view_builder *b = view_begin(scr, name);
	int rc = 0;

	CHECK(b != NULL);
	for (int i = 0; b && i < 32 && (int32_t)lv_obj_get_child_count(scr) == children; i++)
		rc = view_step(b);
	CHECK_EQ((int32_t)lv_obj_get_child_count(scr), children + 1);
	CHECK_EQ(rc, 0);
	rc = view_step(b);
	CHECK_EQ(rc, 0);
	CHECK(view_end(b, false) == NULL);
	CHECK_EQ((int32_t)lv_obj_get_child_count(scr), children);
}

/* Build the page of wrapping Pickers, whose day Picker takes its limit and its value from
 * two subjects the test registers */
static lv_obj_t *build_wrap(void)
{
	lv_subject_t *most = lv_subject_create(LV_SUBJECT_TYPE_INT);
	lv_subject_t *day = lv_subject_create(LV_SUBJECT_TYPE_INT);

	CHECK(most && day);
	CHECK_EQ(test_component("t_crown_wrap", WRAP), 0);
	if (!most || !day)
		return NULL;
	lv_subject_set_int(most, 31);
	lv_subject_set_int(day, 31);
	CHECK_EQ(loader_subject("t_crown_wrap", "edit.max", most), 0);
	CHECK_EQ(loader_subject("t_crown_wrap", "edit.day", day), 0);
	return loader_create(lv_screen_active(), "t_crown_wrap");
}

/* The pixels of a picture that are of exactly one color, and the box around them, in px from
 * the object's top left corner */
struct ink {
	unsigned n;
	int32_t x1, y1, x2, y2;
};

/* What obj draws in a color */
static struct ink ink(lv_obj_t *obj, uint32_t color)
{
	struct ink k = { .x1 = INT32_MAX, .y1 = INT32_MAX, .x2 = -1, .y2 = -1 };
	lv_draw_buf_t *shot;
	int32_t room;

	lv_obj_update_layout(obj);
	shot = lv_snapshot_take(obj, LV_COLOR_FORMAT_ARGB8888);
	CHECK(shot != NULL);
	if (!shot)
		return k;
	/* A shadow has room of its own around the object, the same on each side */
	room = ((int32_t)shot->header.w - lv_obj_get_width(obj)) / 2;
	for (int32_t y = 0; y < (int32_t)shot->header.h; y++) {
		const uint8_t *p = shot->data + (uint32_t)y * shot->header.stride;

		for (int32_t x = 0; x < (int32_t)shot->header.w; x++, p += 4) {
			if (lv_color_to_u32(lv_color_make(p[2], p[1], p[0])) !=
			    (0xff000000 | color))
				continue;
			k.n++;
			k.x1 = LV_MIN(k.x1, x - room);
			k.x2 = LV_MAX(k.x2, x - room);
			k.y1 = LV_MIN(k.y1, y - room);
			k.y2 = LV_MAX(k.y2, y - room);
		}
	}
	lv_draw_buf_destroy(shot);
	return k;
}

#define VALUE_INK   0xffffff
#define CAPTION_INK 0x00ff00
#define OPTION_INK  0x0000ff

/* A captioned Picker that the crown does not turn: its value over its caption, and no option */
static void check_captioned(lv_obj_t *picker, const char *value, const char *caption)
{
	lv_obj_t *over = lv_obj_find_by_name(picker, "value");
	lv_obj_t *under = lv_obj_find_by_name(picker, "caption");

	CHECK(!lv_obj_has_state(picker, LV_STATE_FOCUSED));
	CHECK(over && under);
	if (!over || !under)
		return;
	CHECK(lv_obj_is_visible(over) && lv_obj_is_visible(under));
	CHECK_STR(lv_label_get_text(over), value);
	CHECK_STR(lv_label_get_text(under), caption);
	CHECK(ink(picker, VALUE_INK).n > 0);
	CHECK(ink(picker, CAPTION_INK).n > 0);
	CHECK_EQ(ink(picker, OPTION_INK).n, 0);
}

/* The same Picker as the target: its value between two options, and no caption */
static void check_opened(lv_obj_t *picker, int32_t value)
{
	struct ink selected = ink(picker, VALUE_INK), around = ink(picker, OPTION_INK);
	int32_t shown;

	CHECK(lv_obj_has_state(picker, LV_STATE_FOCUSED));
	CHECK(plan_picker_value(picker, &shown));
	CHECK_EQ(shown, value);
	CHECK(selected.n > 0 && around.n > 0);
	CHECK(around.y1 < selected.y1 && around.y2 > selected.y2);
	CHECK_EQ(ink(picker, CAPTION_INK).n, 0);
}

/* The heights of the numbers a Picker draws over black, from the top down: rows that have a color
 * inside its border, up to one that has none. What has faded to a third is none */
static unsigned heights(lv_obj_t *picker, int32_t *height, unsigned most)
{
	lv_draw_buf_t *shot = lv_snapshot_take(picker, LV_COLOR_FORMAT_ARGB8888);
	int32_t w = lv_obj_get_width(picker), end = lv_obj_get_height(picker) - 3, from = -1;
	unsigned n = 0;

	CHECK(shot != NULL);
	if (!shot)
		return 0;
	for (int32_t y = 3; y <= end; y++) {
		const uint8_t *p = shot->data + (uint32_t)y * shot->header.stride;
		bool lit = false;

		for (int32_t x = w / 4; y < end && x < w - w / 4; x++)
			lit |= LV_MAX3(p[4 * x], p[4 * x + 1], p[4 * x + 2]) > 0x55;
		if (lit && from < 0)
			from = y;
		if (lit || from < 0)
			continue;
		if (n < most)
			height[n++] = y - from;
		from = -1;
	}
	lv_draw_buf_destroy(shot);
	return n;
}

/* The options are drawn whole all along a turn, each as large as the value or as the others are at
 * rest: neither cuts the other, nor the Picker's edge one of them */
static void check_whole(lv_obj_t *page, lv_obj_t *picker)
{
	lv_obj_t *lines = lv_obj_get_child(picker, 0);
	int32_t rest[3] = { 0 }, now[4], at = lv_obj_get_style_y(lines, LV_PART_MAIN);
	unsigned between = 0;

	CHECK_EQ(heights(picker, rest, 3), 3);
	CHECK_EQ(rest[0], rest[2]);
	CHECK(rest[1] > rest[0] + 6);
	printf("  options %d and %d px high\n", (int)rest[0], (int)rest[1]);
	CHECK(gui_crown_turn(page, 1, 6));
	for (unsigned t = 0; t < 3000 && wheel_moving(picker); t += 5) {
		unsigned n;

		osal_sleep_ms(5);
		gui_step();
		if (lv_obj_get_style_y(lines, LV_PART_MAIN) == at)
			continue;
		at = lv_obj_get_style_y(lines, LV_PART_MAIN);
		between++;
		n = heights(picker, now, 4);
		CHECK(n >= 2 && n <= 4);
		for (unsigned i = 0; i < n; i++) {
			if (LV_ABS(now[i] - rest[0]) <= 2 || LV_ABS(now[i] - rest[1]) <= 2)
				continue;
			printf("  FAIL %s:%d: %d px high with the lines at %d, not %d or %d\n",
			       __FILE__, __LINE__, (int)now[i], (int)at, (int)rest[0],
			       (int)rest[1]);
			test_failures++;
		}
	}
	CHECK(between >= 4);
	CHECK(!wheel_moving(picker));
}

/* A finger that lifts where it went down, dy below the center of obj */
static void tap_below(lv_obj_t *obj, int32_t dy, int32_t wobble)
{
	int32_t x, y;

	center(obj, &x, &y);
	point(x, y + dy, true);
	point(x, y + dy + wobble, true);
	point(x, y + dy + wobble, false);
	settle();
}

/* The captioned day Picker as the target comes and goes. The press that makes it the target
 * selects nothing, though an option then shows under the finger; one that moves turns it, and
 * the next tap takes an option. The value keeps its place across, and its caption follows the
 * crown, the subjects and the language. */
static void check_caption(void)
{
	lv_obj_t *page, *minutes, *plain, *days, *names;
	const lv_font_t *own, *others;
	struct ink rest, open, turned;
	lv_subject_t *most, *day;
	lv_area_t field, over, under;
	int32_t width;
	char language[8];

	snprintf(language, sizeof(language), "%s", text_language());
	text_set_language("en");
	page = build_wrap();
	CHECK(page != NULL);
	if (!page)
		goto restore;
	minutes = part(page, "minutes");
	plain = part(page, "plain");
	days = part(page, "days");
	names = part(page, "names");
	most = loader_subject_find("t_crown_wrap", "edit.max");
	day = loader_subject_find("t_crown_wrap", "edit.day");
	CHECK(minutes && plain && days && names && most && day);
	if (!(minutes && plain && days && names && most && day))
		goto out;

	/* A Picker with no look of its own keeps the theme's band and has no more objects */
	CHECK_EQ(lv_obj_get_child_count(minutes), 1);
	CHECK_EQ(lv_obj_get_style_bg_opa(minutes, LV_PART_SELECTED), LV_OPA_COVER);
	CHECK(!lv_color_eq(lv_obj_get_style_text_color(minutes, LV_PART_SELECTED),
			   lv_obj_get_style_text_color(minutes, LV_PART_MAIN)));
	/* One that only says how its other options look shows them as the target or not, and its
	 * selected one in the Picker's own style and color, without the band */
	CHECK_EQ(lv_obj_get_child_count(plain), 1);
	CHECK_EQ(lv_obj_get_style_bg_opa(plain, LV_PART_SELECTED), LV_OPA_TRANSP);
	CHECK(lv_color_eq(lv_obj_get_style_text_color(plain, LV_PART_SELECTED),
			  lv_color_hex(VALUE_INK)));
	own = lv_obj_get_style_text_font(plain, LV_PART_SELECTED);
	others = lv_obj_get_style_text_font(plain, LV_PART_MAIN);
	CHECK(own->line_height > others->line_height);
	wheel_show(plain, 2);
	CHECK(ink(plain, OPTION_INK).n > 0);
	tap(plain);
	check_opened(plain, 2);
	check_whole(page, plain);
	check_opened(plain, 3);

	/* The day at rest: the two lines centered in the field together */
	check_captioned(days, "31", "Date");
	rest = ink(days, VALUE_INK);
	CHECK(ink(days, CAPTION_INK).y1 > rest.y2);
	lv_obj_get_coords(days, &field);
	lv_obj_get_coords(lv_obj_find_by_name(days, "value"), &over);
	lv_obj_get_coords(lv_obj_find_by_name(days, "caption"), &under);
	CHECK_EQ(over.y2 + 1, under.y1);
	CHECK(LV_ABS((over.y1 - field.y1) - (field.y2 - under.y2)) <= 1);
	CHECK(lv_obj_get_style_text_font(lv_obj_find_by_name(days, "value"), 0) == own);

	/* Chosen by a tap where the next day comes to show, by a finger that wobbles: still the
	 * same day, now alone in the middle, and no change is told */
	s_changes = 0;
	tap_below(days, others->line_height, 4);
	check_opened(days, 31);
	CHECK_EQ(s_changes, 0);
	CHECK(!lv_obj_has_state(days, LV_STATE_PRESSED));
	open = ink(days, VALUE_INK);
	CHECK(open.x1 == rest.x1 && open.x2 == rest.x2);
	CHECK_EQ(open.y2 - open.y1, rest.y2 - rest.y1);
	CHECK(LV_ABS(open.y1 - rest.y1 - lv_area_get_height(&under) / 2) <= 1);
	/* The same tap again takes the option under it, which comes to the same place */
	tap_below(days, others->line_height, 0);
	check_opened(days, 1);
	CHECK_EQ(s_changes, 1);
	CHECK_EQ(s_seen, 1);
	turned = ink(days, VALUE_INK);
	CHECK(LV_ABS(turned.y1 - open.y1) <= 1 && LV_ABS(turned.y2 - open.y2) <= 1);

	/* Another target while the options still move: the caption comes back at once, under what
	 * the crown has turned to, four options for as many contacts as six detents have */
	CHECK(gui_crown_turn(page, 6, 24));
	CHECK(wheel_moving(days));
	tap(minutes);
	CHECK(!wheel_moving(days));
	settle();
	check_captioned(days, "5", "Date");
	/* What it shows follows the subjects of its value and of its limit, as the options do */
	lv_subject_set_int(day, 30);
	check_captioned(days, "30", "Date");
	lv_subject_set_int(most, 28);
	check_captioned(days, "28", "Date");
	/* The caption of another language waits for its outlines */
	text_set_language("zh");
	settle();
	check_captioned(days, "28", "\u65e5\u671f");
	text_set_language("en");
	settle();
	check_captioned(days, "28", "Date");

	/* A finger that moves as it chooses turns it at once, to an option in its place */
	s_changes = 0;
	drag(days, 0, -2 * others->line_height, true);
	settle();
	CHECK(s_changes >= 1);
	CHECK(s_seen >= 1 && s_seen < 28);
	check_opened(days, (int32_t)s_seen);
	turned = ink(days, VALUE_INK);
	CHECK(LV_ABS(turned.y1 - open.y1) <= 1 && LV_ABS(turned.y2 - open.y2) <= 1);

	/* A caption with no look of its own has the Picker's */
	CHECK_STR(lv_label_get_text(lv_obj_find_by_name(names, "value")), "Two");
	CHECK_STR(lv_label_get_text(lv_obj_find_by_name(names, "caption")), "Name");
	CHECK(lv_obj_get_style_text_font(lv_obj_find_by_name(names, "caption"), 0) ==
	      lv_obj_get_style_text_font(names, 0));
	CHECK(lv_color_eq(lv_obj_get_style_text_color(lv_obj_find_by_name(names, "caption"), 0),
			  lv_obj_get_style_text_color(names, 0)));
	/* ... and both lines the width of its options, which is the same as the target */
	lv_obj_update_layout(names);
	width = lv_obj_get_width(names);
	CHECK(width > 0);
	CHECK_EQ(lv_obj_get_width(lv_obj_find_by_name(names, "value")),
		 lv_obj_get_content_width(names));
	tap(names);
	lv_obj_update_layout(names);
	CHECK(gui_crown_active(page) == names);
	CHECK_EQ(lv_obj_get_width(names), width);
	CHECK_EQ(focused(page), 1);
	CHECK_EQ(click_focusable(page), 0);
	CHECK_EQ(lv_anim_count_running(), s_rest);
out:
	drop(page, "t_crown_wrap");
restore:
	text_set_language(language);
}

/* A Picker's value, one of the days' 1 to 30 */
static int32_t value_of(lv_obj_t *days)
{
	int32_t value = 0;

	CHECK(plan_picker_value(days, &value));
	return value;
}

/* The values its subject gives the day Picker, the crown's target, on its first day, while the
 * user moves its options: the one it told, as an application that keeps the value publishes it;
 * an older one it told, late; and one of the application's own. None ends the motion or takes a
 * turn back. The newest is what it shows once at rest */
static void check_bound(lv_obj_t *page, lv_obj_t *days, lv_subject_t *day)
{
	lv_obj_t *options = lv_obj_get_child(days, 0);
	unsigned changes = s_changes;
	int32_t x, y, at;

	/* Each option is told as it comes to the middle, and its value comes back while the next is
	 * on its way: a turn goes on from the one before. Six contacts are an option */
	CHECK_EQ(value_of(days), 1);
	for (int32_t v = 2; v <= 6; v++) {
		CHECK(gui_crown_turn(page, 1, 6));
		for (unsigned t = 0; t < 400 && (int32_t)s_seen != v; t += 5) {
			osal_sleep_ms(5);
			gui_step();
		}
		CHECK_EQ(s_seen, v);
		CHECK_EQ(value_of(days), v);
		CHECK(wheel_moving(days));
		at = lv_obj_get_y_aligned(options);
		lv_subject_set_int(day, v == 4 ? 2 : v);
		CHECK_EQ(value_of(days), v);
		CHECK_EQ(lv_obj_get_y_aligned(options), at);
	}
	settle();
	CHECK_EQ(value_of(days), 6);
	CHECK_EQ(lv_anim_count_running(), s_rest);

	/* Values of the application's own: the newest, once the options are at rest */
	CHECK(gui_crown_turn(page, 1, 6));
	lv_subject_set_int(day, 20);
	lv_subject_set_int(day, 21);
	CHECK_EQ(value_of(days), 6);
	CHECK(wheel_moving(days));
	settle();
	CHECK_EQ(value_of(days), 21);
	CHECK_EQ(lv_anim_count_running(), s_rest);
	CHECK(s_changes >= changes + 6);
	changes = s_changes;

	/* A finger that rests on the options does not move them: a value shows at once. The same
	 * finger moves them, slowly, and has them until they are at rest after its lift */
	center(days, &x, &y);
	point(x, y, true);
	lv_subject_set_int(day, 15);
	CHECK_EQ(value_of(days), 15);
	at = lv_obj_get_y_aligned(options);
	for (int i = 1; i <= 16; i++)
		point(x, y - i, true);
	CHECK(lv_obj_get_y_aligned(options) < at);
	at = lv_obj_get_y_aligned(options);
	lv_subject_set_int(day, 25);
	CHECK_EQ(lv_obj_get_y_aligned(options), at);
	osal_sleep_ms(100);
	gui_step();
	CHECK_EQ(lv_obj_get_y_aligned(options), at);
	CHECK_EQ(value_of(days), 15);
	point(x, y - 16, false);
	CHECK_EQ(value_of(days), 15);
	settle();
	CHECK_EQ(value_of(days), 25);
	CHECK_EQ(lv_anim_count_running(), s_rest);
	/* It went back to the option it had: the application was told nothing */
	CHECK_EQ(s_changes, changes);
}

/* Three range Pickers as crown targets: the wrapping one of sixty, the default; one of five
 * that does not wrap; and a wrapping one of thirty-one whose limit a subject lowers, so the
 * turn counts the options there are. A wrapping Picker's turn is steps modulo its options,
 * the last to the first and the first to the last, each change told once; a turn that ends
 * where it began tells nothing. A Picker that does not wrap still stops at its ends. */
static void check_wrap(void)
{
	lv_obj_t *page = build_wrap(), *minutes, *plain, *days;
	lv_subject_t *most, *day;
	int32_t value;

	CHECK(page != NULL);
	if (!page) {
		loader_component_drop("t_crown_wrap");
		return;
	}
	minutes = part(page, "minutes");
	plain = part(page, "plain");
	days = part(page, "days");
	most = loader_subject_find("t_crown_wrap", "edit.max");
	day = loader_subject_find("t_crown_wrap", "edit.day");
	CHECK(minutes && plain && days && most && day);
	if (!(minutes && plain && days && most && day)) {
		drop(page, "t_crown_wrap");
		return;
	}
	CHECK_EQ(lv_roller_get_option_count(minutes), 60);
	CHECK_EQ(lv_roller_get_option_count(plain), 5);
	CHECK_EQ(lv_roller_get_option_count(days), 31);
	CHECK(gui_crown_active(page) == minutes);
	CHECK_EQ(focused(page), 1);

	/* Three options from the last-but-one: round to the second, each told once */
	wheel_show(minutes, 58);
	s_changes = 0;
	CHECK(options_by(page, 3));
	CHECK_EQ(lv_roller_get_selected(minutes), 1);
	CHECK(plan_picker_value(minutes, &value));
	CHECK_EQ(value, 1);
	CHECK_EQ(s_changes, 3);
	CHECK_EQ(s_seen, 1);
	/* One detent back from the first: the last */
	wheel_show(minutes, 0);
	CHECK(options_by(page, -1));
	CHECK_EQ(lv_roller_get_selected(minutes), 59);
	CHECK_EQ(s_changes, 4);
	CHECK_EQ(s_seen, 59);
	/* Round more than once in a turn: on whole options, and the last is told */
	CHECK(gui_crown_turn(page, 100, 400));
	settle();
	CHECK(plan_picker_value(minutes, &value));
	CHECK_EQ(s_seen, value);
	CHECK_EQ(lv_anim_count_running(), s_rest);

	/* The limit of the day Picker comes down to 28: its turn counts 28 options, and the
	 * twenty-eighth goes round to the first and back */
	lv_subject_set_int(most, 28);
	CHECK_EQ(lv_roller_get_option_count(days), 28);
	lv_subject_set_int(day, 28);
	CHECK(plan_picker_value(days, &value));
	CHECK_EQ(value, 28);
	tap(days);
	CHECK(gui_crown_active(page) == days);
	s_changes = 0;
	CHECK(gui_crown_turn(page, 1, 4));
	settle();
	CHECK(plan_picker_value(days, &value));
	CHECK_EQ(value, 1);
	CHECK_EQ(lv_roller_get_selected(days), 0);
	CHECK_EQ(s_changes, 1);
	CHECK_EQ(s_seen, 1);
	CHECK(gui_crown_turn(page, -1, -4));
	settle();
	CHECK(plan_picker_value(days, &value));
	CHECK_EQ(value, 28);
	CHECK_EQ(s_changes, 2);
	CHECK_EQ(s_seen, 28);
	/* ... and up to 30: the turn ends on the thirtieth, which no longer goes round to the
	 * first from the twenty-ninth */
	lv_subject_set_int(most, 30);
	lv_subject_set_int(day, 29);
	CHECK_EQ(lv_roller_get_option_count(days), 30);
	CHECK(gui_crown_turn(page, 1, 4));
	settle();
	CHECK(plan_picker_value(days, &value));
	CHECK_EQ(value, 30);
	CHECK_EQ(s_changes, 3);
	CHECK(gui_crown_turn(page, 1, 4));
	settle();
	CHECK(plan_picker_value(days, &value));
	CHECK_EQ(value, 1);
	CHECK_EQ(s_changes, 4);
	CHECK_EQ(s_seen, 1);

	check_bound(page, days, day);

	/* A Picker that does not wrap stops at its last and its first, each told once, and a
	 * turn at an end tells nothing */
	tap(plain);
	CHECK(gui_crown_active(page) == plain);
	CHECK(gui_crown_turn(page, 10, 40));
	settle();
	CHECK(plan_picker_value(plain, &value));
	CHECK_EQ(value, 4);
	CHECK_EQ(s_seen, 4);
	s_changes = 0;
	CHECK(gui_crown_turn(page, 1, 4));
	settle();
	CHECK_EQ(s_changes, 0);
	CHECK(gui_crown_turn(page, -10, -40));
	settle();
	CHECK(plan_picker_value(plain, &value));
	CHECK_EQ(value, 0);
	CHECK_EQ(s_seen, 0);
	CHECK_EQ(lv_anim_count_running(), s_rest);

	/* A finger's drag on the wrapping Picker moves it too, and the roller tells the change
	 * itself: the value is the option's, wherever the roller's repeated pages show it */
	tap(minutes);
	CHECK(gui_crown_active(page) == minutes);
	s_changes = 0;
	drag(minutes, 0, -40, true);
	settle();
	CHECK(s_changes >= 1);
	CHECK(plan_picker_value(minutes, &value));
	CHECK_EQ(s_seen, value);
	CHECK_EQ(lv_roller_get_selected(minutes), (uint32_t)value);
	CHECK_EQ(lv_anim_count_running(), s_rest);

	/* A value that still waits for the options to rest goes with the page */
	tap(days);
	CHECK(gui_crown_turn(page, 1, 4));
	lv_subject_set_int(day, 12);
	drop(page, "t_crown_wrap");
	CHECK_EQ(lv_anim_count_running(), s_rest);
	settle();
}

static void check_lifetime(void)
{
	lv_obj_t *page = build("t_crown_root", ROOT);
	lv_mem_monitor_t before, after;

	CHECK(page != NULL);
	if (!page) {
		loader_component_drop("t_crown_root");
		return;
	}
	CHECK(gui_crown_active(page) == page);
	CHECK(lv_obj_has_state(page, LV_STATE_FOCUSED));
	CHECK(gui_crown_turn(page, 1, 4));
	settle();
	CHECK_EQ(top(page), 56);
	CHECK_EQ(lv_anim_count_running(), s_rest);
	drop(page, "t_crown_root");

	/* Deleted while a turn is in motion: nothing reaches the state after it */
	page = build("t_crown_scroll", SCROLL);
	CHECK(page != NULL);
	CHECK(gui_crown_turn(page, 1, 4));
	CHECK_EQ(lv_anim_count_running(), s_rest + 1);
	drop(page, "t_crown_scroll");
	settle();
	CHECK_EQ(lv_anim_count_running(), s_rest);

	/* The same twenty times over: the memory comes back each time */
	page = build("t_crown_scroll", SCROLL);
	CHECK(page != NULL);
	drop(page, "t_crown_scroll");
	before = memory();
	for (unsigned i = 0; i < 20; i++) {
		page = build("t_crown_scroll", SCROLL);
		if (!page)
			break;
		CHECK(gui_crown_turn(page, 1, 4));
		drop(page, "t_crown_scroll");
	}
	settle();
	after = memory();
	check_released(&before, &after);
	CHECK_EQ(lv_anim_count_running(), s_rest);

	/* The same with a page of range Pickers, turned and dragged: the options the loader
	 * generates, the numbers each Picker keeps, the observers a maxBind and a bind attach
	 * and a caption's labels come back with the page each time */
	page = build_wrap();
	CHECK(page != NULL);
	if (page) {
		drop(page, "t_crown_wrap");
		before = memory();
		for (unsigned i = 0; i < 20; i++) {
			page = build_wrap();
			if (!page)
				break;
			CHECK(gui_crown_turn(page, 1, 4));
			drag(part(page, "minutes"), 0, -40, true);
			tap(part(page, i % 2 ? "days" : "names"));
			drop(page, "t_crown_wrap");
		}
		settle();
		after = memory();
		check_released(&before, &after);
	}
	CHECK_EQ(lv_anim_count_running(), s_rest);

	/* A build cancelled once its root has a target: the state goes with the root, and the
	 * component's with the component. The first of two identical rounds, each from no
	 * component to no component, warms what the second compares */
	for (unsigned round = 0; round < 2; round++) {
		if (round)
			before = memory();
		CHECK_EQ(test_component("t_crown_scroll", SCROLL), 0);
		cancel_after_root("t_crown_scroll");
		loader_component_drop("t_crown_scroll");
		if (round) {
			after = memory();
			check_released(&before, &after);
		}
	}
	CHECK_EQ(lv_anim_count_running(), s_rest);
}

void test_crown(void)
{
	lv_obj_t *page;

	s_pointer = gui_pointer_create(lv_display_get_default());
	CHECK(s_pointer != NULL);
	if (!s_pointer)
		return;
	s_indev = gui_pointer_indev(s_pointer);
	CHECK(s_indev != NULL);
	CHECK_EQ(loader_action("crown_change", crown_change), 0);

	/* Every object the loader builds leaves the focused state of a press to LVGL out: a
	 * Picker's own label, which it makes for itself, too */
	page = build("t_crown_pickers", PICKERS);
	CHECK(page != NULL);
	if (!page) {
		loader_component_drop("t_crown_pickers");
		return;
	}
	CHECK_EQ(click_focusable(page), 0);
	CHECK(lv_obj_get_child_count(part(page, "p2")) > 0);
	CHECK_EQ(click_focusable(part(page, "p2")), 0);
	drop(page, "t_crown_pickers");

	check_scroll();
	check_step();
	check_row();
	check_snap();
	check_pairing();
	check_pickers();
	check_wrap();
	check_caption();
	check_none();
	check_haptics();
	check_lifetime();
}
