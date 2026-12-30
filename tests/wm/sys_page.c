// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * wm tests: the tests' own system pages, as the window management's would be, with no app and
 * no thread. One makes a label and counts how often it is made and deleted, taps on it and holds
 * on it, and answers a crown turn as told when a test installs its turn operation; the other
 * fails, once it has made a label, which its box is to take away with it.
 */
#include "harness.h"

#include "wm/input.h"

int test_sys_created;
int test_sys_destroyed;
int test_sys_clicked;
int test_sys_held;
int test_sys_hold_result;

/* The view create() last returned, and what its turn operation was asked and answered */
lv_obj_t *test_sys_view;
lv_obj_t *test_sys_turn_view;
int test_sys_turns;
int test_sys_turn_steps, test_sys_turn_phases;
bool test_sys_turn_answer;

static void sys_clicked(lv_event_t *e)
{
	(void)e;
	test_sys_clicked++;
}

static lv_obj_t *sys_create(lv_obj_t *host)
{
	lv_obj_t *label = lv_label_create(host);

	lv_label_set_text(label, TEST_SYS_TEXT);
	lv_obj_set_size(label, LV_PCT(100), LV_PCT(100));
	lv_obj_set_clickable(label, true);
	lv_obj_add_event_cb(label, sys_clicked, LV_EVENT_CLICKED, NULL);
	test_sys_created++;
	test_sys_view = label;
	return label;
}

static void sys_destroy(lv_obj_t *view)
{
	(void)view;
	test_sys_destroyed++;
}

static int sys_hold(void)
{
	test_sys_held++;
	return test_sys_hold_result;
}

/* The page's turn operation, which a test installs: counts the asks, notes the view and the event,
 * and answers as told */
bool test_sys_turn(lv_obj_t *view, const struct wm_input *ev)
{
	test_sys_turns++;
	test_sys_turn_view = view;
	test_sys_turn_steps = ev->steps;
	test_sys_turn_phases = ev->phases;
	return test_sys_turn_answer;
}

struct pm_sys_page test_sys_page = {
	.name = "tsys",
	.create = sys_create,
	.destroy = sys_destroy,
	.hold = sys_hold,
};

static lv_obj_t *broken_create(lv_obj_t *host)
{
	lv_label_set_text(lv_label_create(host), TEST_SYS_BROKEN_TEXT);
	return NULL;
}

const struct pm_sys_page test_sys_broken = {
	.name = "tbroken",
	.create = broken_create,
};
