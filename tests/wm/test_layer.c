// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * wm tests: the layer stack. Each rule counts its calls, and takes the drag with a slide between
 * two pages when told to, or the hold; the page under the finger counts LVGL's clicks, so that a
 * drag or a hold nobody took shows as a click.
 */
#include "harness.h"

#include "datacenter/topics/power.h"
#include "datacenter/topics/system.h"
#include "gui/gesture.h"
#include "gui/gui.h"
#include "gui/transition.h"
#include "wm/layer.h"
#include "wm/display.h"

#include <string.h>

enum {
	A_LEFT,
	B_EDGE,
	B_UP,
	B_ANY_UP,
	H_HOLD,
	H_LEFT,
	NRULES
};

static int s_calls[NRULES];
static bool s_take, s_later;
static int s_clicks;
static lv_obj_t *s_page[2];

static struct tr_run *rule(const struct gesture *g, void *user)
{
	int which = (int)(intptr_t)user;

	s_calls[which]++;
	if (!s_take)
		return NULL;
	if (g->dir == GESTURE_HOLD)
		return GESTURE_TAKEN;
	if (s_later)
		return GESTURE_LATER;
	return tr_start(s_page[1], s_page[0], TR_FROM_RIGHT, TR_DRAG, NULL, NULL);
}

#define RULE(dir, edge, which) { dir, edge, rule, (void *)(intptr_t)(which), #which, false }

static const struct layer_rule s_a_rules[] = {
	RULE(GESTURE_LEFT, LAYER_ANY_EDGE, A_LEFT),
};

/* Up from the bottom edge fits both rules for up: the first counts */
static const struct layer_rule s_b_rules[] = {
	RULE(GESTURE_RIGHT, GESTURE_EDGE_LEFT, B_EDGE),
	RULE(GESTURE_UP, GESTURE_EDGE_BOTTOM, B_UP),
	RULE(GESTURE_UP, LAYER_ANY_EDGE, B_ANY_UP),
};

/* A hold from anywhere, as the root's with the watch face in the middle; and a drag */
static const struct layer_rule s_h_rules[] = {
	RULE(GESTURE_HOLD, LAYER_ANY_EDGE, H_HOLD),
	RULE(GESTURE_LEFT, LAYER_ANY_EDGE, H_LEFT),
};

static int s_uncovered;

static void uncovered(void)
{
	s_uncovered++;
}

static const struct layer s_a = { .name = "a", .rules = s_a_rules, .nrules = 1 };
static const struct layer s_b = { .name = "b", .rules = s_b_rules, .nrules = 3 };
static const struct layer s_h = { .name = "h", .rules = s_h_rules, .nrules = 2 };
static const struct layer s_c = { .name = "c", .rules = NULL, .nrules = 0 };

static void on_click(lv_event_t *e)
{
	(void)e;
	s_clicks++;
}

static lv_obj_t *page(void)
{
	lv_obj_t *p = lv_obj_create(lv_screen_active());

	lv_obj_remove_style_all(p);
	lv_obj_set_size(p, LV_PCT(100), LV_PCT(100));
	lv_obj_set_style_bg_opa(p, LV_OPA_COVER, 0);
	lv_obj_set_scrollable(p, false);
	lv_obj_add_event_cb(p, on_click, LV_EVENT_CLICKED, NULL);
	return p;
}

/*
 * A drag from (x, y) by (dx, dy): whether it was taken, by the rule which, and no other rule; -1
 * for none at all. A drag clicks nothing, taken or not.
 */
static void check_drag(int32_t x, int32_t y, int32_t dx, int32_t dy, int which, bool taken)
{
	int before[NRULES];
	int clicks = s_clicks;

	for (int i = 0; i < NRULES; i++)
		before[i] = s_calls[i];
	swipe(x, y, dx, dy, 4, 20, true);
	CHECK_EQ(tr_busy(), taken);
	finger(20, x + dx, y + dy, false);
	tr_finish(tr_for(s_page[0]));
	CHECK_EQ(s_clicks, clicks);
	for (int i = 0; i < NRULES; i++)
		CHECK_EQ(s_calls[i], before[i] + (i == which ? 1 : 0));
}

/*
 * A press at (x, y), moved by dx after half the hold time, then held for ms in all and let go:
 * whether the rule which was called, and no other, and whether the press was taken, which LVGL
 * then does not click, nor one that has moved as far as a drag
 */
static void check_hold(int32_t x, int32_t y, int32_t dx, uint32_t ms, int which, bool taken)
{
	int before[NRULES];
	int clicks = s_clicks;

	for (int i = 0; i < NRULES; i++)
		before[i] = s_calls[i];
	finger(0, x, y, true);
	finger(CONFIG_JANUS_GESTURE_HOLD_MS / 2, x + dx, y, true);
	finger(ms - CONFIG_JANUS_GESTURE_HOLD_MS / 2, x + dx, y, true);
	finger(20, x + dx, y, false);
	tr_finish(tr_for(s_page[0]));
	CHECK_EQ(s_clicks, clicks + (taken || LV_ABS(dx) >= CONFIG_JANUS_GESTURE_SLOP_PX ? 0 : 1));
	for (int i = 0; i < NRULES; i++)
		CHECK_EQ(s_calls[i], before[i] + (i == which ? 1 : 0));
}

/* A drag a layer has no transition for yet stays that layer's: one opened meanwhile gets none */
static void check_later(void)
{
	int calls, others = s_calls[A_LEFT], clicks = s_clicks;

	CHECK_EQ(layer_push(&s_h), 0);
	s_take = s_later = true;
	calls = s_calls[H_LEFT];
	swipe(200, 120, -90, 0, 3, 16, true);
	CHECK(s_calls[H_LEFT] > calls);
	calls = s_calls[H_LEFT];
	s_later = false;
	CHECK_EQ(layer_push(&s_a), 0);
	finger(16, 80, 120, true);
	finger(16, 50, 120, false);
	gesture_retry();
	CHECK(!tr_busy());
	CHECK_EQ(s_calls[A_LEFT], others);
	layer_remove(&s_a);
	/* On top again, but the drag was given up */
	gesture_retry();
	CHECK(!tr_busy());
	CHECK_EQ(s_calls[H_LEFT], calls);
	CHECK_EQ(s_clicks, clicks);
	layer_remove(&s_h);
	s_take = false;
}

/* The layers that went with the light, by name */
static char s_gone[16];
static const struct layer s_p, s_q, s_r;

static void p_dark(void)
{
	strcat(s_gone, "p");
	layer_remove(&s_p);
}

/* Takes the one under it with it */
static void q_dark(void)
{
	strcat(s_gone, "q");
	layer_remove(&s_q);
	layer_remove(&s_p);
}

static void r_dark(void)
{
	strcat(s_gone, "r");
	layer_remove(&s_r);
}

static const struct layer s_p = { .name = "p", .dark = p_dark };
static const struct layer s_q = { .name = "q", .dark = q_dark };
static const struct layer s_r = { .name = "r", .dark = r_dark };

static void screen(enum dc_screen_state state)
{
	const struct dc_system_screen s = { .state = state };

	CHECK_EQ(dc_publish(&dc_system_screen, &s, sizeof(s)), DC_OK);
	gui_step();
}

/* What is there for the moment goes as the screen goes dark, from the top down, a modal layer too,
 * and the rest stays as it was */
static void check_dark(void)
{
	screen(DC_SCREEN_ON);
	CHECK_EQ(layer_push(&s_a), 0);
	CHECK_EQ(layer_push(&s_p), 0);
	CHECK_EQ(layer_push(&s_b), 0);
	CHECK_EQ(layer_push_modal(&s_r), 0);
	screen(DC_SCREEN_ON);
	CHECK_EQ(layer_count(), 4);
	screen(DC_SCREEN_OFF);
	CHECK_EQ(strcmp(s_gone, "rp"), 0);
	CHECK(!layer_modal());
	CHECK(layer_count() == 2 && layer_at(0) == &s_a && layer_at(1) == &s_b);
	screen(DC_SCREEN_ON);
	CHECK_EQ(layer_count(), 2);
	/* One that is gone with another is not asked */
	s_gone[0] = '\0';
	CHECK_EQ(layer_push(&s_p), 0);
	CHECK_EQ(layer_push(&s_q), 0);
	screen(DC_SCREEN_OFF);
	CHECK_EQ(strcmp(s_gone, "q"), 0);
	CHECK_EQ(layer_count(), 2);
	screen(DC_SCREEN_ON);
	layer_remove(&s_a);
	layer_remove(&s_b);
}

/* The time to the dark starts with each use */
static void check_used(void)
{
	wm_display_used();
	CHECK(wm_display_idle() < 20);
	osal_sleep_ms(60);
	CHECK(wm_display_idle() >= 60 && wm_display_idle() < 200);
	CHECK_EQ(wm_display_next(false, false, wm_display_idle(), 50), DISPLAY_TIMEOUT);
	wm_display_used();
	CHECK_EQ(wm_display_next(false, false, wm_display_idle(), 50), DISPLAY_KEEP);
	osal_sleep_ms(60);
	wm_display_lit();
	CHECK_EQ(wm_display_next(false, false, wm_display_idle(), 50), DISPLAY_KEEP);
}

/* Something looked at without a touch keeps the screen lit, and the time starts as that ends */
static void check_watched(void)
{
	struct dc_power_battery battery = { .percent = 50 };

	wm_display_lit();
	wm_display_watch(true);
	osal_sleep_ms(60);
	CHECK_EQ(wm_display_next(false, false, wm_display_idle(), 50), DISPLAY_KEEP);
	/* To say so again is not to use the watch */
	wm_display_watch(true);
	CHECK(wm_display_idle() >= 60);
	/* Nor is there anything to look on with the last of the battery */
	battery.level = DC_BATTERY_LOW;
	CHECK_EQ(dc_publish(&dc_power_battery, &battery, sizeof(battery)), DC_OK);
	CHECK_EQ(wm_display_next(false, false, wm_display_idle(), 50), DISPLAY_KEEP);
	battery.level = DC_BATTERY_CRITICAL;
	CHECK_EQ(dc_publish(&dc_power_battery, &battery, sizeof(battery)), DC_OK);
	CHECK_EQ(wm_display_next(false, false, wm_display_idle(), 50), DISPLAY_TIMEOUT);
	battery.level = DC_BATTERY_OK;
	CHECK_EQ(dc_publish(&dc_power_battery, &battery, sizeof(battery)), DC_OK);
	CHECK_EQ(wm_display_next(false, false, wm_display_idle(), 50), DISPLAY_KEEP);
	wm_display_watch(false);
	CHECK(wm_display_idle() < 20);
	CHECK_EQ(wm_display_next(false, false, wm_display_idle(), 50), DISPLAY_KEEP);
	osal_sleep_ms(60);
	/* Nor does the end of what was not there start the time */
	wm_display_watch(false);
	CHECK_EQ(wm_display_next(false, false, wm_display_idle(), 50), DISPLAY_TIMEOUT);
}

static void check_stack(void)
{
	static const struct layer operation = { .name = "operation", .keep_visible = true };

	CHECK(layer_top() == NULL);
	CHECK_EQ(layer_count(), 0);
	CHECK_EQ(layer_push(&operation), 0);
	CHECK_EQ(wm_display_next(false, false, 20000, 10000), DISPLAY_KEEP);
	CHECK_EQ(layer_push(&s_b), 0);
	CHECK_EQ(wm_display_next(false, false, 20000, 10000), DISPLAY_TIMEOUT);
	layer_remove(&s_b);
	CHECK_EQ(wm_display_next(false, false, 20000, 10000), DISPLAY_KEEP);
	layer_remove(&operation);
	CHECK_EQ(wm_display_next(false, false, 20000, 10000), DISPLAY_TIMEOUT);
	CHECK(layer_at(0) == NULL);
	CHECK_EQ(layer_push(NULL), -1);
	CHECK_EQ(layer_push(&s_a), 0);
	CHECK_EQ(layer_push(&s_a), -1);
	CHECK_EQ(layer_push(&s_b), 0);
	CHECK_EQ(layer_push(&s_c), 0);
	CHECK(layer_top() == &s_c);
	CHECK_EQ(layer_count(), 3);

	/* Out of the middle: the others keep their order */
	layer_remove(&s_b);
	CHECK_EQ(layer_count(), 2);
	CHECK(layer_at(0) == &s_a && layer_at(1) == &s_c);
	CHECK(layer_at(2) == NULL);
	layer_remove(&s_b);
	CHECK_EQ(layer_count(), 2);
	layer_remove(&s_c);
	CHECK(layer_top() == &s_a);
	layer_remove(&s_a);
	CHECK(layer_top() == NULL);

	/* On top again: told once the layer above has gone, not for one under it, nor for one that
	 * was not there, nor as it goes itself */
	{
		static const struct layer told = { .name = "told", .uncovered = uncovered };

		CHECK_EQ(layer_push(&s_a), 0);
		CHECK_EQ(layer_push(&told), 0);
		layer_remove(&s_a);
		layer_remove(&s_b);
		CHECK_EQ(s_uncovered, 0);
		CHECK_EQ(layer_push(&s_a), 0);
		CHECK_EQ(layer_push(&s_b), 0);
		layer_remove(&s_a);
		CHECK_EQ(s_uncovered, 0);
		layer_remove(&s_b);
		CHECK_EQ(s_uncovered, 1);
		layer_remove(&told);
		CHECK_EQ(s_uncovered, 1);
	}

	/* Full: the same layer cannot go in twice, so as many of their own */
	{
		static struct layer many[CONFIG_JANUS_LAYER_MAX + 1];

		for (int i = 0; i < CONFIG_JANUS_LAYER_MAX; i++)
			CHECK_EQ(layer_push(&many[i]), 0);
		CHECK_EQ(layer_push(&many[CONFIG_JANUS_LAYER_MAX]), -1);
		CHECK_EQ(layer_count(), CONFIG_JANUS_LAYER_MAX);
		for (int i = 0; i < CONFIG_JANUS_LAYER_MAX; i++)
			layer_remove(&many[i]);
	}
	CHECK_EQ(layer_count(), 0);
}

static void check_rules(void)
{
	int32_t h = lv_display_get_vertical_resolution(lv_display_get_default());

	/* No layers: nobody takes anything */
	check_drag(100, 100, -40, 0, -1, false);

	layer_push(&s_a);
	layer_push(&s_b);
	s_take = true;
	/* Right from the left edge is b's; from anywhere else, nobody's */
	check_drag(5, 100, 40, 0, B_EDGE, true);
	check_drag(100, 100, 40, 0, -1, false);
	/* The first rule that fits; and up from elsewhere, the next one that does */
	check_drag(100, h - 5, 0, -40, B_UP, true);
	check_drag(100, 100, 0, -40, B_ANY_UP, true);
	/* a's left is not looked at while b is on top */
	check_drag(100, 100, -40, 0, -1, false);
	/* A rule that gives nothing leaves the drag to LVGL */
	s_take = false;
	check_drag(5, 100, 40, 0, B_EDGE, false);

	/* b out: a is on top, and only a counts */
	layer_remove(&s_b);
	s_take = true;
	check_drag(100, 100, -40, 0, A_LEFT, true);
	check_drag(5, 100, 40, 0, -1, false);
	layer_remove(&s_a);
	s_take = false;
}

static void check_holds(void)
{
	int32_t slop = CONFIG_JANUS_GESTURE_SLOP_PX;
	uint32_t hold = CONFIG_JANUS_GESTURE_HOLD_MS;

	layer_push(&s_h);
	s_take = true;
	/* Held for the time: the hold rule takes it */
	check_hold(100, 100, 0, hold, H_HOLD, true);
	/* A ms short: nobody is asked, and it is LVGL's tap */
	check_hold(100, 100, 0, hold - 1, -1, false);
	/* Moved before the time: a drag, never a hold, however long it is held */
	check_hold(100, 100, -slop, hold * 2, H_LEFT, true);
	check_hold(100, 100, slop, hold * 2, -1, false);
	/* The rule says not now: LVGL's */
	s_take = false;
	check_hold(100, 100, 0, hold, H_HOLD, false);

	/* A layer on top without a hold rule: nobody takes it, h's is not looked at */
	s_take = true;
	layer_push(&s_a);
	check_hold(100, 100, 0, hold, -1, false);
	layer_remove(&s_a);
	layer_remove(&s_h);
	s_take = false;
}

static int s_near, s_over;
static bool s_could;

static bool near(enum gesture_edge edge, bool down)
{
	CHECK_EQ(edge, GESTURE_EDGE_BOTTOM);
	if (down)
		s_near++;
	else
		s_over++;
	return s_could;
}

/* A finger at an edge that a rule is for: the layer hears of it, and that it is over, whatever is
 * on top by then. One that could not take a drag from there now hears of it only as it is asked */
static void check_near(void)
{
	static const struct layer low = {
		.name = "low", .rules = s_b_rules, .nrules = 3, .near = near
	};
	int32_t h = lv_display_get_vertical_resolution(lv_display_get_default());

	CHECK_EQ(layer_push(&low), 0);
	for (int could = 0; could < 2; could++) {
		s_could = could;
		s_near = s_over = 0;
		finger(0, 100, h - 5, true);
		CHECK(s_near == 1 && s_over == 0);
		CHECK_EQ(layer_push(&s_a), 0);
		finger(20, 100, h - 5, false);
		CHECK(s_near == 1 && s_over == could);
		/* Not that one's */
		finger(0, 100, h - 5, true);
		finger(20, 100, h - 5, false);
		CHECK(s_near == 1 && s_over == could);
		layer_remove(&s_a);
		finger(0, 100, 100, true);
		finger(20, 100, 100, false);
		CHECK(s_near == 1 && s_over == could);
	}
	layer_remove(&low);
}

/* A layer may have its drags from an edge from farther in, and going aside: it hears of a finger as
 * far in, and has one that goes up to twice as far across as away from the edge. Any other layer's
 * are as they were */
static void check_reach(void)
{
	static const struct layer wide = {
		.name = "wide", .rules = s_b_rules, .nrules = 3, .near = near, .reach = 100
	};
	static const struct layer usual = {
		.name = "usual", .rules = s_b_rules, .nrules = 3, .near = near
	};
	int32_t h = lv_display_get_vertical_resolution(lv_display_get_default());

	s_take = s_could = true;
	for (int i = 0; i < 2; i++) {
		int in = i ? CONFIG_JANUS_GESTURE_EDGE_PX : 100;

		CHECK_EQ(layer_push(i ? &usual : &wide), 0);
		s_near = s_over = 0;
		finger(0, 100, h - in, true);
		CHECK_EQ(s_near, 1);
		finger(20, 100, h - in, false);
		finger(0, 100, h - in - 1, true);
		finger(20, 100, h - in - 1, false);
		CHECK(s_near == 1 && s_over == 1);
		/* The first of the two rules for up is the one from the edge */
		check_drag(100, h - in, 0, -40, B_UP, true);
		check_drag(100, h - in - 1, 0, -40, B_ANY_UP, true);
		check_drag(100, h - 20, -60, -40, i ? -1 : B_UP, !i);
		check_drag(100, h - 20, 60, -40, i ? -1 : B_UP, !i);
		check_drag(100, h - 20, -100, -40, -1, false);
		check_drag(100, h - in - 1, -60, -40, -1, false);
		layer_remove(i ? &usual : &wide);
	}
	s_take = false;
}

void test_layer(void)
{
	s_page[0] = page();
	s_page[1] = page();
	lv_obj_set_hidden(s_page[1], true);
	lv_obj_update_layout(lv_screen_active());

	CHECK_EQ(layer_init(), 0);
	/* The gestures have one receiver */
	CHECK_EQ(layer_init(), -1);

	check_stack();
	check_near();
	check_reach();
	check_dark();
	check_used();
	check_watched();
	check_rules();
	check_holds();
	check_later();

	lv_obj_delete(s_page[0]);
	lv_obj_delete(s_page[1]);
}
