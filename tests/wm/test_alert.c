// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * wm tests: the gate for alerts (wm/overlay/alert.c), with the test in the place of the services:
 * it publishes health/sat, health/goal, quiet/now and system/screen. An alert lights the screen,
 * comes with one pulse and its text in the language in use, and goes in each of the ways there are,
 * leaving what was under it and nothing of its own. It is gone with Do Not Disturb, waits a minute
 * at most for another panel, here a pairing's, and gives way to one. Two kinds come one after the
 * other, and of one kind the newest counts.
 */
#include "harness.h"
#include "settings_pages.h"

#include "datacenter/datacenter.h"
#include "datacenter/topics/health.h"
#include "datacenter/topics/phone.h"
#include "datacenter/topics/quiet.h"
#include "datacenter/topics/system.h"
#include "gui/gui.h"
#include "overlay/alert.h"
#include "overlay/phone.h"
#include "wm/display.h"
#include "wm/input.h"
#include "wm/layer.h"
#include "wm/power.h"

#include <string.h>

#define SHOWN_MS 10000
#define WAIT_MS	 60000

static void turn(uint32_t ms)
{
	run_for(ms);
	/* As wm_poll() has them, which these tests do not run */
	phone_panel_poll();
	alert_poll();
	run_for(5);
}

/* A long time in which nothing is to happen but what a poll makes happen */
static void later(uint32_t ms)
{
	osal_sleep_ms(ms - 10);
	turn(5);
}

static void screen(uint8_t state)
{
	const struct dc_system_screen s = { .state = state };

	CHECK_EQ(dc_publish(&dc_system_screen, &s, sizeof(s)), DC_OK);
	turn(5);
}

static void quiet(bool on)
{
	const struct dc_quiet_now q = { .on = on };

	CHECK_EQ(dc_publish(&dc_quiet_now, &q, sizeof(q)), DC_OK);
	turn(5);
}

static void sat(uint16_t minutes)
{
	const struct dc_health_sat s = { .minutes = minutes };

	CHECK_EQ(dc_publish(&dc_health_sat, &s, sizeof(s)), DC_OK);
	turn(5);
}

static void goal(uint32_t steps)
{
	const struct dc_health_goal g = { .steps = steps };

	CHECK_EQ(dc_publish(&dc_health_goal, &g, sizeof(g)), DC_OK);
	turn(5);
}

static bool top_is(const char *name)
{
	const struct layer *top = layer_top();

	return top && !strcmp(top->name, name);
}

/* A phone's question, whose panel holds the modal slot */
static void pairing(bool asks)
{
	const struct dc_phone_pairing p = {
		.state = asks ? DC_PAIRING_ASKING : DC_PAIRING_IDLE,
		.number = 7,
	};

	CHECK_EQ(dc_publish(&dc_phone_pairing, &p, sizeof(p)), DC_OK);
	for (int i = 0; i < 100 && top_is("phone") != asks; i++)
		turn(5);
	CHECK_EQ(top_is("phone"), asks);
	/* Its pulse is counted */
	run_for(10);
}

static bool on_top(void)
{
	return top_is("alert");
}

/* The alert that says so, once it is there; NULL after half a second */
static lv_obj_t *alert(const char *line, unsigned int from)
{
	lv_obj_t *view, *label = NULL;

	for (int i = 0; i < 100 && !on_top(); i++)
		turn(5);
	view = on_top() ? lv_obj_get_child(lv_layer_top(), 0) : NULL;
	if (view)
		label = lv_obj_find_by_name(view, "line");
	if (!label || strcmp(lv_label_get_text(label), line)) {
		printf("  FAIL %s:%u: \"%s\", not \"%s\"\n", __FILE__, from,
		       label ? lv_label_get_text(label) : "(no alert)", line);
		test_failures++;
		return NULL;
	}
	CHECK_EQ(lv_obj_get_child_count(lv_layer_top()), 1);
	CHECK(layer_modal() && alert_active());
	/* Its pulse is counted */
	run_for(10);
	return view;
}

/* No alert now, nor in a while */
static void none(unsigned int from)
{
	for (int i = 0; i < 40 && !on_top(); i++)
		turn(5);
	if (on_top() || alert_active() || lv_obj_get_child_count(lv_layer_top())) {
		printf("  FAIL %s:%u: an alert is there\n", __FILE__, from);
		test_failures++;
	}
}

static bool key(enum wm_input_kind kind, int steps)
{
	const struct wm_input ev = { .kind = kind, .steps = steps, .phases = 4 * steps };
	bool taken = wm_input(&ev);

	turn(5);
	return taken;
}

/* Every way out, each at once, and the layer that was on top is on top again */
static void ends(void)
{
	const struct layer *under = layer_top();
	unsigned int alerts = test_alerts;
	lv_obj_t *view;

	sat(60);
	view = alert("1 hour without a walk", __LINE__);
	if (!view)
		return;
	CHECK_EQ(test_alerts, alerts + 1);
	/* The crown turns nothing, neither here nor under it */
	CHECK(!key(WM_INPUT_CROWN_TURN, 3));
	CHECK(on_top());
	tap(view, "ok");
	CHECK(layer_top() == under && !alert_active());
	none(__LINE__);

	sat(90);
	CHECK(alert("90 minutes without a walk", __LINE__) != NULL);
	CHECK(key(WM_INPUT_CROWN_PRESS, 0));
	CHECK(layer_top() == under);

	sat(120);
	CHECK(alert("2 hours without a walk", __LINE__) != NULL);
	CHECK(key(WM_INPUT_SIDE_PRESS, 0));
	CHECK(layer_top() == under);

	/* Down closes it, wherever the finger begins, on the button too; other ways do not */
	goal(10000);
	CHECK(alert("10,000 steps today", __LINE__) != NULL);
	swipe(200, 350, 0, -120, 6, 15, false);
	swipe(100, 200, 150, 0, 6, 15, false);
	turn(5);
	CHECK(on_top());
	swipe(200, 340, 0, 100, 6, 15, false);
	turn(5);
	CHECK(layer_top() == under);
	none(__LINE__);

	/* By itself after 10 s */
	goal(100);
	CHECK(alert("100 steps today", __LINE__) != NULL);
	later(SHOWN_MS - 500);
	CHECK(on_top());
	later(600);
	CHECK(layer_top() == under);
	none(__LINE__);
	CHECK_EQ(test_alerts, alerts + 5);
}

static void do_not_disturb(void)
{
	unsigned int alerts = test_alerts;

	/* All the alerts before this one came with nobody publishing it */
	quiet(true);
	sat(60);
	goal(10000);
	none(__LINE__);
	/* Nor in the dark, which stays dark */
	(void)wm_display_next(true, false, 0, 0);
	screen(DC_SCREEN_OFF);
	(void)wm_display_next(true, false, 0, 0);
	sat(60);
	CHECK_EQ(wm_display_next(true, false, 0, 0), DISPLAY_KEEP);
	screen(DC_SCREEN_ON);
	/* What it held back does not come later */
	quiet(false);
	none(__LINE__);
	/* Turned on while an alert waits, and off again before there is room */
	pairing(true);
	sat(60);
	quiet(true);
	quiet(false);
	pairing(false);
	none(__LINE__);
	/* And in the last moment, while its page is on its way */
	CHECK_EQ(dc_publish(&dc_health_sat, &(struct dc_health_sat){ 60 },
			    sizeof(struct dc_health_sat)),
		 DC_OK);
	gui_step();
	CHECK(alert_active() && !on_top());
	quiet(true);
	none(__LINE__);
	quiet(false);
	CHECK_EQ(test_alerts, alerts + 1);
	sat(60);
	CHECK(alert("1 hour without a walk", __LINE__) != NULL);
	/* One that is shown stays, and takes nothing new */
	quiet(true);
	sat(120);
	CHECK(alert("1 hour without a walk", __LINE__) != NULL);
	key(WM_INPUT_CROWN_PRESS, 0);
	quiet(false);
}

static void in_the_way(void)
{
	unsigned int alerts;

	/* A panel that goes after 5 s */
	pairing(true);
	alerts = test_alerts;
	sat(60);
	later(5000);
	CHECK(!on_top() && !alert_active());
	CHECK_EQ(test_alerts, alerts);
	pairing(false);
	CHECK(alert("1 hour without a walk", __LINE__) != NULL);
	CHECK_EQ(test_alerts, alerts + 1);
	key(WM_INPUT_CROWN_PRESS, 0);

	/* One that stays for longer than an alert waits */
	pairing(true);
	alerts = test_alerts;
	sat(60);
	later(WAIT_MS + 100);
	pairing(false);
	none(__LINE__);
	CHECK_EQ(test_alerts, alerts);
	/* And for a little less */
	pairing(true);
	sat(60);
	later(WAIT_MS - 1000);
	pairing(false);
	CHECK(alert("1 hour without a walk", __LINE__) != NULL);

	/* A question comes over it: it has been seen, and does not come again */
	pairing(true);
	CHECK(!on_top());
	pairing(false);
	none(__LINE__);
	/* And the power menu, with an alert whose page is on its way: that comes after it */
	CHECK_EQ(dc_publish(&dc_health_sat, &(struct dc_health_sat){ 75 },
			    sizeof(struct dc_health_sat)),
		 DC_OK);
	gui_step();
	CHECK(alert_active() && !on_top());
	CHECK_EQ(wm_power_open(), 0);
	CHECK(!alert_active());
	for (int i = 0; i < 100 && !layer_modal(); i++)
		turn(5);
	CHECK(layer_modal() && !on_top());
	wm_power_close();
	CHECK(alert("75 minutes without a walk", __LINE__) != NULL);
	key(WM_INPUT_CROWN_PRESS, 0);
	none(__LINE__);
}

static void dark(void)
{
	unsigned int alerts = test_alerts;

	/* It asks for light, once whatever comes, and is there as it is lit */
	(void)wm_display_next(true, false, 0, 0);
	screen(DC_SCREEN_OFF);
	(void)wm_display_next(true, false, 0, 0);
	CHECK_EQ(wm_display_next(true, false, 0, 0), DISPLAY_KEEP);
	sat(60);
	CHECK_EQ(wm_display_next(true, false, 0, 0), DISPLAY_LIGHT);
	CHECK_EQ(lv_obj_get_child_count(lv_layer_top()), 0);
	CHECK_EQ(test_alerts, alerts);
	screen(DC_SCREEN_ON);
	CHECK(alert("1 hour without a walk", __LINE__) != NULL);
	CHECK_EQ(test_alerts, alerts + 1);

	/* Dark with it on the screen, and another one waiting: both are over, and it stays dark */
	goal(10000);
	(void)wm_display_next(false, false, 0, 0);
	screen(DC_SCREEN_OFF);
	CHECK(!on_top() && !alert_active());
	CHECK_EQ(wm_display_next(true, false, 0, 0), DISPLAY_KEEP);
	screen(DC_SCREEN_ON);
	none(__LINE__);

	/* Lit for it, and dark again before there was anything to see */
	screen(DC_SCREEN_OFF);
	sat(60);
	CHECK_EQ(wm_display_next(true, false, 0, 0), DISPLAY_LIGHT);
	CHECK_EQ(dc_publish(&dc_system_screen, &(struct dc_system_screen){ DC_SCREEN_ON },
			    sizeof(struct dc_system_screen)),
		 DC_OK);
	gui_step();
	CHECK(alert_active() && !on_top());
	screen(DC_SCREEN_OFF);
	CHECK(!alert_active());
	CHECK_EQ(wm_display_next(true, false, 0, 0), DISPLAY_KEEP);
	screen(DC_SCREEN_ON);
	none(__LINE__);

	/* The light never came, and somebody turns it on much later */
	screen(DC_SCREEN_OFF);
	sat(60);
	(void)wm_display_next(true, false, 0, 0);
	later(WAIT_MS + 100);
	screen(DC_SCREEN_ON);
	none(__LINE__);
	CHECK_EQ(test_alerts, alerts + 1);
	/* The screen times out over an alert as over anything else */
	sat(60);
	CHECK(alert("1 hour without a walk", __LINE__) != NULL);
	CHECK_EQ(wm_display_next(false, false, 60000, 10000), DISPLAY_TIMEOUT);
	key(WM_INPUT_CROWN_PRESS, 0);
}

static void several(void)
{
	unsigned int alerts = test_alerts;
	lv_obj_t *view;

	/* Two kinds, the first first, and the other as it has gone */
	pairing(true);
	alerts = test_alerts;
	goal(10000);
	sat(60);
	pairing(false);
	CHECK(alert("10,000 steps today", __LINE__) != NULL);
	CHECK_EQ(test_alerts, alerts + 1);
	turn(200);
	CHECK(alert("10,000 steps today", __LINE__) != NULL);
	key(WM_INPUT_CROWN_PRESS, 0);
	CHECK(alert("1 hour without a walk", __LINE__) != NULL);
	CHECK_EQ(test_alerts, alerts + 2);

	/* A newer one of the kind that is shown takes its place, for 10 s more, with a pulse */
	view = lv_obj_get_child(lv_layer_top(), 0);
	later(SHOWN_MS - 1000);
	sat(120);
	CHECK(alert("2 hours without a walk", __LINE__) == view);
	CHECK_EQ(test_alerts, alerts + 3);
	later(SHOWN_MS - 1000);
	CHECK(on_top());
	later(1100);
	CHECK(!on_top());
	none(__LINE__);

	/* And of the kind that waits, with its time to wait */
	pairing(true);
	alerts = test_alerts;
	sat(60);
	later(WAIT_MS - 1000);
	sat(75);
	later(2000);
	pairing(false);
	CHECK(alert("75 minutes without a walk", __LINE__) != NULL);
	key(WM_INPUT_CROWN_PRESS, 0);
	none(__LINE__);
	CHECK_EQ(test_alerts, alerts + 1);
}

static void language(void)
{
	lv_obj_t *view;

	sat(90);
	view = alert("90 minutes without a walk", __LINE__);
	if (!view)
		return;
	shows(view, "line", "90 minutes without a walk", __LINE__);
	publish_language("zh");
	turn(20);
	/* "Sat for 90 minutes already" */
	CHECK(alert("\xe5\xb7\xb2\xe7\xbb\x8f\xe5\x9d\x90\xe4\xba\x86 90 "
		    "\xe5\x88\x86\xe9\x92\x9f",
		    __LINE__) == view);
	publish_language("en");
	turn(20);
	CHECK(alert("90 minutes without a walk", __LINE__) == view);
	key(WM_INPUT_CROWN_PRESS, 0);
	/* With nothing shown a change touches nothing */
	publish_language("zh");
	turn(20);
	publish_language("en");
	turn(20);
	none(__LINE__);
}

void test_alert(void)
{
	lv_mem_monitor_t before, after;
	struct dc_quiet_now q;

	CHECK_EQ(dc_read(&dc_quiet_now, &q, sizeof(q)), DC_ENODATA);
	screen(DC_SCREEN_ON);
	alert_start();
	none(__LINE__);
	ends();
	/* Without a motor that takes it, or with one switched off, there is the page */
	test_alert_status = DC_EBUSY;
	sat(60);
	CHECK(alert("1 hour without a walk", __LINE__) != NULL);
	turn(200);
	CHECK(on_top());
	key(WM_INPUT_CROWN_PRESS, 0);
	test_alert_status = DC_OK;
	do_not_disturb();
	in_the_way();
	dark();
	several();
	language();
	/* Shown and gone again, an alert has left nothing in LVGL's memory */
	for (int round = 0; round < 2; round++) {
		lv_mem_monitor(&before);
		sat(60);
		CHECK(alert("1 hour without a walk", __LINE__) != NULL);
		key(WM_INPUT_CROWN_PRESS, 0);
		goal(10000);
		CHECK(alert("10,000 steps today", __LINE__) != NULL);
		later(SHOWN_MS + 100);
		none(__LINE__);
		lv_mem_monitor(&after);
	}
	CHECK_EQ(after.used_cnt, before.used_cnt);
	/* Nor is a page still registered, with its fonts, which are few places for all overlays */
	CHECK(gui_component_create(lv_layer_top(), "alert_sat") == NULL);
	CHECK(gui_component_create(lv_layer_top(), "alert_goal") == NULL);
}
