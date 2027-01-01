// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * wm tests: what a phone brings to the screen. First the panels (wm/overlay/phone.c), with the
 * test in the place of the link and the companion: it publishes phone/pairing and phone/locate and
 * takes the answers. A question shows its number and the seconds left, says yes or no once,
 * whatever is tapped after, and comes back for another one only. It goes without a word unless the
 * user's yes came to nothing. A panel lights a dark screen, waits for it, is before the search and
 * the battery's panel, and leaves nothing of it behind. Then Settings' Phone
 * page by the state of phone/link, a phone's name being text and no template, and by each value of
 * phone/features, and the commands of its rows and of the page to unpair, with their replies in
 * time, late and refused.
 */
#include "harness.h"
#include "settings_pages.h"

#include "datacenter/datacenter.h"
#include "datacenter/topics/phone.h"
#include "datacenter/topics/system.h"
#include "gui/gui.h"
#include "overlay/phone.h"
#include "settings/settings.h"
#include "wm/display.h"
#include "wm/input.h"
#include "wm/layer.h"
#include "wm/page_manager.h"

#include <string.h>

/* The phone's side of the commands, on an executor of the test's, run by the runner */
static dc_exec_t s_ex;
static struct {
	unsigned int replies, stops, finds, forgets;
	uint8_t accept, seconds;
	dc_call_t find, forget;
} s_got;

static void kick(void *user)
{
	(void)user;
}

static void on_pair_reply(dc_call_t call, const void *args, void *user)
{
	(void)user;
	s_got.replies++;
	s_got.accept = ((const struct dc_phone_pair_reply *)args)->accept;
	dc_reply(call, DC_OK, NULL);
}

static void on_locate_stop(dc_call_t call, const void *args, void *user)
{
	(void)args;
	(void)user;
	s_got.stops++;
	dc_reply(call, DC_OK, NULL);
}

static void on_find(dc_call_t call, const void *args, void *user)
{
	(void)user;
	s_got.finds++;
	s_got.seconds = ((const struct dc_phone_find *)args)->seconds;
	s_got.find = call;
}

static void on_forget(dc_call_t call, const void *args, void *user)
{
	(void)args;
	(void)user;
	s_got.forgets++;
	s_got.forget = call;
}

static void turn(uint32_t ms)
{
	run_for(ms);
	/* As wm_poll() has it, which these tests do not run */
	phone_panel_poll();
	dc_exec_run(s_ex);
	run_for(5);
}

static void screen(uint8_t state)
{
	const struct dc_system_screen s = { .state = state };

	CHECK_EQ(dc_publish(&dc_system_screen, &s, sizeof(s)), DC_OK);
	turn(10);
}

/* A question with ms left for the answer */
static void asks(uint32_t number, uint32_t ms)
{
	const struct dc_phone_pairing p = { .state = DC_PAIRING_ASKING,
					    .number = number,
					    .until_ms = osal_time_ms() + ms };

	CHECK_EQ(dc_publish(&dc_phone_pairing, &p, sizeof(p)), DC_OK);
	turn(10);
}

static void pairing(uint8_t state, uint32_t number)
{
	const struct dc_phone_pairing p = { .state = state, .number = number };

	if (state == DC_PAIRING_ASKING) {
		asks(number, 29000);
		return;
	}
	CHECK_EQ(dc_publish(&dc_phone_pairing, &p, sizeof(p)), DC_OK);
	turn(10);
}

static void locating(uint8_t on, uint32_t until_ms)
{
	const struct dc_phone_locate l = { .on = on, .until_ms = until_ms };

	CHECK_EQ(dc_publish(&dc_phone_locate, &l, sizeof(l)), DC_OK);
	turn(10);
}

/* The panel on top that has a part of that name, once it is there; NULL after half a second */
static lv_obj_t *panel(const char *name)
{
	const struct layer *top;

	for (int i = 0; i < 100; i++) {
		lv_obj_t *obj = lv_obj_find_by_name(lv_layer_top(), name);

		top = layer_top();
		if (obj && top && !strcmp(top->name, "phone")) {
			CHECK(layer_modal() && top->keep_visible);
			CHECK_EQ(lv_obj_get_child_count(lv_layer_top()), 1);
			return lv_obj_get_child(lv_layer_top(), 0);
		}
		turn(5);
	}
	return NULL;
}

/* No panel now, nor in a while */
static void none(unsigned int line)
{
	const struct layer *top;

	for (int i = 0; i < 20; i++)
		turn(5);
	top = layer_top();
	if (lv_obj_get_child_count(lv_layer_top()) || (top && !strcmp(top->name, "phone")) ||
	    phone_panel_active()) {
		printf("  FAIL %s:%u: a panel is there\n", __FILE__, line);
		test_failures++;
	}
}

static void crown(void)
{
	const struct wm_input press = { .kind = WM_INPUT_CROWN_PRESS };

	CHECK(wm_input(&press));
	turn(10);
}

static void says(lv_obj_t *view, const char *name, const char *text, unsigned int line)
{
	lv_obj_t *label = part(view, name);

	if (label && strcmp(lv_label_get_text(label), text)) {
		printf("  FAIL %s:%u: %s says %s\n", __FILE__, line, name,
		       lv_label_get_text(label));
		test_failures++;
	}
}

static void pairings(void)
{
	lv_obj_t *view;
	unsigned int alerts = test_alerts;

	/* The number whole, with its zeros; yes is told once; then the phone has the last word */
	pairing(DC_PAIRING_ASKING, 4829);
	view = panel("number");
	CHECK(view != NULL);
	if (!view)
		return;
	turn(10);
	CHECK_EQ(test_alerts, alerts + 1);
	says(view, "number", "004 829", __LINE__);
	says(view, "action", "Allow", __LINE__);
	CHECK(!lv_obj_is_hidden(part(view, "left")) && !lv_obj_is_hidden(part(view, "refuse")));
	CHECK(lv_obj_is_hidden(part(view, "done")) && !lv_obj_is_hidden(part(view, "ask")));
	tap(view, "allow");
	turn(10);
	CHECK(s_got.replies == 1 && s_got.accept == 1);
	pairing(DC_PAIRING_WAITING, 4829);
	says(view, "action", "Connecting\xe2\x80\xa6", __LINE__);
	says(view, "number", "004 829", __LINE__);
	CHECK(lv_obj_is_hidden(part(view, "left")) && lv_obj_is_hidden(part(view, "refuse")));
	tap(view, "allow");
	crown();
	CHECK_EQ(s_got.replies, 1);
	CHECK(panel("number") == view);
	pairing(DC_PAIRING_DONE, 0);
	CHECK(!lv_obj_is_hidden(part(view, "done")) && lv_obj_is_hidden(part(view, "ask")));
	pairing(DC_PAIRING_IDLE, 0);
	none(__LINE__);

	/* Refused, at once and for good, without a word on the failure the user made */
	pairing(DC_PAIRING_ASKING, 482913);
	view = panel("number");
	CHECK(view != NULL);
	if (!view)
		return;
	says(view, "number", "482 913", __LINE__);
	tap(view, "refuse");
	CHECK(lv_obj_get_child_count(lv_layer_top()) == 0);
	turn(10);
	CHECK(s_got.replies == 2 && s_got.accept == 0);
	none(__LINE__);
	pairing(DC_PAIRING_FAILED, 0);
	noticed(NULL, __LINE__);
	/* Another question is asked, and the crown refuses it */
	pairing(DC_PAIRING_ASKING, 5);
	CHECK(panel("number") != NULL);
	crown();
	CHECK(s_got.replies == 3 && s_got.accept == 0);
	none(__LINE__);
	/* One follows without an end of the one before */
	pairing(DC_PAIRING_ASKING, 6);
	CHECK(panel("number") != NULL);
	/* Nobody has answered, or who asked has gone: not a word either */
	pairing(DC_PAIRING_FAILED, 0);
	noticed(NULL, __LINE__);
	none(__LINE__);
	/* A yes, and the phone gives up */
	pairing(DC_PAIRING_ASKING, 7);
	view = panel("number");
	CHECK(view != NULL);
	if (!view)
		return;
	tap(view, "allow");
	turn(10);
	CHECK(s_got.replies == 4 && s_got.accept == 1);
	pairing(DC_PAIRING_WAITING, 7);
	pairing(DC_PAIRING_FAILED, 0);
	noticed("Couldn't pair", __LINE__);
	pairing(DC_PAIRING_IDLE, 0);
	none(__LINE__);
	/* Connected before it was waited for, as a web page, which has no yes of its own */
	pairing(DC_PAIRING_ASKING, 8);
	view = panel("number");
	CHECK(view != NULL);
	if (!view)
		return;
	tap(view, "allow");
	turn(10);
	CHECK(s_got.replies == 5 && s_got.accept == 1);
	pairing(DC_PAIRING_DONE, 0);
	CHECK(panel("done") == view && !lv_obj_is_hidden(part(view, "done")));
	pairing(DC_PAIRING_IDLE, 0);
	none(__LINE__);
	/* Done, with nobody having been asked here: nothing to show */
	pairing(DC_PAIRING_DONE, 0);
	none(__LINE__);
	pairing(DC_PAIRING_IDLE, 0);
	CHECK_EQ(s_got.replies, 5);
}

/* The seconds left, which change by themselves, as much of the ring as they are of 30, and both in
 * another colour from 10 on. At 0 the panel waits for the topic, whose word it is */
static void counts(void)
{
	lv_obj_t *view, *ring, *seconds;
	lv_color_t color;
	int32_t angle;

	asks(1, 28400);
	view = panel("number");
	CHECK(view != NULL);
	if (!view)
		return;
	/* The panel's page took a while: 28 s and a bit, or a little less, are left */
	seconds = part(view, "seconds");
	ring = lv_obj_get_child(part(view, "left"), 0);
	CHECK(lv_obj_has_class(ring, &lv_arc_class));
	color = lv_obj_get_style_text_color(seconds, 0);
	asks(2, 11900);
	says(view, "seconds", "12", __LINE__);
	CHECK(lv_color_eq(lv_obj_get_style_text_color(seconds, 0), color));
	angle = lv_arc_get_angle_end(ring);
	turn(850);
	says(view, "seconds", "12", __LINE__);
	turn(100);
	says(view, "seconds", "11", __LINE__);
	/* A 30th of the ring */
	CHECK_EQ(angle - lv_arc_get_angle_end(ring), 12);
	turn(850);
	says(view, "seconds", "11", __LINE__);
	CHECK(lv_color_eq(lv_obj_get_style_text_color(seconds, 0), color));
	turn(200);
	says(view, "seconds", "10", __LINE__);
	CHECK(!lv_color_eq(lv_obj_get_style_text_color(seconds, 0), color));
	CHECK(lv_color_eq(lv_obj_get_style_arc_color(ring, LV_PART_INDICATOR),
			  lv_obj_get_style_text_color(seconds, 0)));
	/* Another question, back to where it was; and one whose time is over */
	asks(3, 29000);
	says(view, "seconds", "29", __LINE__);
	CHECK(lv_color_eq(lv_obj_get_style_text_color(seconds, 0), color));
	asks(4, 300);
	says(view, "seconds", "1", __LINE__);
	turn(1500);
	says(view, "seconds", "0", __LINE__);
	CHECK(panel("number") == view);
	CHECK_EQ(s_got.replies, 5);
	pairing(DC_PAIRING_FAILED, 0);
	noticed(NULL, __LINE__);
	pairing(DC_PAIRING_IDLE, 0);
	none(__LINE__);
}

/* A dark screen is asked to light once, whatever wakes it, and the panel comes as it is lit */
static void dark(void)
{
	(void)wm_display_next(true, false, 0, 0);
	screen(DC_SCREEN_OFF);
	CHECK_EQ(wm_display_next(true, false, 0, 0), DISPLAY_KEEP);
	pairing(DC_PAIRING_ASKING, 1);
	CHECK_EQ(wm_display_next(true, false, 0, 0), DISPLAY_LIGHT);
	CHECK_EQ(lv_obj_get_child_count(lv_layer_top()), 0);
	screen(DC_SCREEN_ON);
	CHECK(panel("number") != NULL);
	/* It does not time out under the question */
	CHECK_EQ(wm_display_next(false, false, 60000, 10000), DISPLAY_KEEP);
	pairing(DC_PAIRING_IDLE, 0);
	none(__LINE__);
	CHECK_EQ(wm_display_next(false, false, 60000, 10000), DISPLAY_TIMEOUT);
	/* The question goes before there is light: nothing comes with it */
	screen(DC_SCREEN_OFF);
	pairing(DC_PAIRING_ASKING, 2);
	pairing(DC_PAIRING_IDLE, 0);
	(void)wm_display_next(true, false, 0, 0);
	screen(DC_SCREEN_ON);
	none(__LINE__);
}

static void searches(void)
{
	lv_obj_t *view, *ring;
	unsigned int alerts, searches;
	int32_t width;

	locating(1, 1000);
	view = panel("wave");
	CHECK(view != NULL);
	if (!view)
		return;
	/* Again and again, to be seen and felt */
	alerts = test_alerts;
	searches = test_searches;
	ring = part(view, "wave");
	turn(300);
	width = lv_obj_get_width(ring);
	turn(200);
	CHECK(lv_obj_get_width(ring) > width);
	turn(3000);
	CHECK(test_searches >= searches + 2);
	CHECK_EQ(test_alerts, alerts);
	/* A phone wants to be paired with meanwhile, and the search goes on after it */
	pairing(DC_PAIRING_ASKING, 3);
	CHECK(panel("number") != NULL);
	pairing(DC_PAIRING_IDLE, 0);
	view = panel("wave");
	CHECK(view != NULL);
	if (!view)
		return;
	/* The power menu takes the place, and gives it back */
	phone_panel_yield();
	CHECK_EQ(lv_obj_get_child_count(lv_layer_top()), 0);
	view = panel("wave");
	CHECK(view != NULL);
	if (!view)
		return;
	tap(view, "found");
	turn(10);
	CHECK_EQ(s_got.stops, 1);
	none(__LINE__);
	/* It is told again, unchanged; then the phone asks once more */
	locating(1, 1000);
	none(__LINE__);
	locating(1, 2000);
	CHECK(panel("wave") != NULL);
	locating(0, 0);
	none(__LINE__);
	CHECK_EQ(s_got.stops, 1);
	locating(1, 3000);
	CHECK(panel("wave") != NULL);
	crown();
	CHECK_EQ(s_got.stops, 2);
	locating(0, 0);
	none(__LINE__);
}

static void link_is(uint8_t state, const char *name)
{
	struct dc_phone_link l = { .state = state };

	strncpy(l.name, name, sizeof(l.name) - 1);
	CHECK_EQ(dc_publish(&dc_phone_link, &l, sizeof(l)), DC_OK);
	turn(10);
}

static void offers(uint8_t ring, bool update)
{
	const struct dc_phone_features f = { .ring = ring, .update = update };

	CHECK_EQ(dc_publish(&dc_phone_features, &f, sizeof(f)), DC_OK);
	turn(10);
}

/* What the page has in that state: the name or that there is none, what it says, and its rows */
static void has(lv_obj_t *page, const char *name, const char *state, bool ring, bool forget,
		unsigned int line)
{
	bool named = name != NULL;

	CHECK_EQ(lv_obj_is_hidden(part(page, "none")), named);
	CHECK_EQ(lv_obj_is_hidden(part(page, "name")), !named);
	if (named)
		shows(page, "name", name, line);
	shows(page, "state", state, line);
	if (lv_obj_is_hidden(part(page, "ring")) == ring ||
	    lv_obj_is_hidden(part(page, "forget")) == forget) {
		printf("  FAIL %s:%u: other rows\n", __FILE__, line);
		test_failures++;
	}
}

/* The page over the Phone page, once its row was tapped and it has slid in */
static lv_obj_t *open_over(lv_obj_t *page, const char *row)
{
	tap(page, row);
	for (int i = 0; i < 200 && pm_open_pending(); i++)
		run_for(5);
	run_for(CONFIG_JANUS_TR_SLIDE_MS + SLIDE_MARGIN_MS);
	CHECK_EQ(pm_depth(), 2);
	return pm_depth() == 2 ? pm_settle() : NULL;
}

static void settled(size_t depth)
{
	run_for(CONFIG_JANUS_TR_SLIDE_MS + SLIDE_MARGIN_MS);
	CHECK_EQ(pm_depth(), depth);
}

static void rings(lv_obj_t *page)
{
	tap(page, "ring");
	turn(10);
	CHECK(s_got.finds == 1 && s_got.seconds == 10);
	/* One at a time */
	tap(page, "ring");
	turn(10);
	CHECK_EQ(s_got.finds, 1);
	dc_reply(s_got.find, DC_OK, NULL);
	noticed("Your phone is ringing", __LINE__);
	tap(page, "ring");
	turn(10);
	CHECK_EQ(s_got.finds, 2);
	dc_reply(s_got.find, DC_EBUSY, NULL);
	noticed("Couldn't reach your phone", __LINE__);
}

static void unpairs(lv_obj_t *page)
{
	lv_obj_t *over = open_over(page, "forget");

	if (!over)
		return;
	/* Cancel changes nothing */
	tap(over, "cancel");
	settled(1);
	turn(10);
	CHECK_EQ(s_got.forgets, 0);

	over = open_over(page, "forget");
	if (!over)
		return;
	tap(over, "forget");
	turn(10);
	CHECK_EQ(s_got.forgets, 1);
	dc_reply(s_got.forget, DC_EBUSY, NULL);
	noticed("Couldn't unpair the phone", __LINE__);
	settled(2);
	/* The page has gone before the reply, which says and closes nothing then */
	tap(over, "forget");
	turn(10);
	tap(over, "cancel");
	settled(1);
	dc_reply(s_got.forget, DC_OK, NULL);
	noticed(NULL, __LINE__);
	settled(1);

	over = open_over(page, "forget");
	if (!over)
		return;
	tap(over, "forget");
	turn(10);
	CHECK_EQ(s_got.forgets, 3);
	link_is(DC_PHONE_NONE, "");
	offers(DC_FEATURE_UNPAIRED, false);
	dc_reply(s_got.forget, DC_OK, NULL);
	noticed("Phone unpaired", __LINE__);
	settled(1);
	has(page, NULL, "Open Janus on your phone to pair", false, false, __LINE__);
}

/* The row to have it ring, and the quiet line, by what the phone can do and by nothing else: all
 * the while it is connected */
static void by_features(lv_obj_t *page)
{
	static const uint8_t others[] = { DC_FEATURE_UNKNOWN, DC_FEATURE_UNPAIRED, DC_FEATURE_AWAY,
					  DC_FEATURE_MISSING, DC_FEATURE_NEVER };
	lv_obj_t *line = part(page, "update"), *row = part(page, "ring");

	for (size_t i = 0; i < sizeof(others); i++) {
		offers(DC_FEATURE_READY, false);
		CHECK(!lv_obj_is_hidden(row) && lv_obj_is_hidden(line));
		offers(others[i], others[i] == DC_FEATURE_MISSING);
		CHECK(lv_obj_is_hidden(row));
		CHECK_EQ(lv_obj_is_hidden(line), others[i] != DC_FEATURE_MISSING);
	}
	offers(DC_FEATURE_MISSING, true);
	shows(page, "update", "Update Janus on your phone", __LINE__);
	/* Of several features one may be there and another not */
	offers(DC_FEATURE_READY, true);
	CHECK(!lv_obj_is_hidden(row) && !lv_obj_is_hidden(line));
	offers(DC_FEATURE_READY, false);
}

static void settings_page(void)
{
	struct pm_page *base = pm_page_build(&settings_desc, "root");
	lv_obj_t *page;

	CHECK(base != NULL);
	if (!base)
		return;
	pm_page_show(base);
	run_for(50);
	CHECK_EQ(settings_desc.system->enter(), 0);
	page = open_page(pm_page_host(base), "phone");
	if (page) {
		link_is(DC_PHONE_UNAVAILABLE, "");
		offers(DC_FEATURE_UNKNOWN, false);
		has(page, NULL, "This watch can't connect to a phone yet.", false, false, __LINE__);
		link_is(DC_PHONE_NONE, "");
		offers(DC_FEATURE_UNPAIRED, false);
		has(page, NULL, "Open Janus on your phone to pair", false, false, __LINE__);
		link_is(DC_PHONE_AWAY, "Pixel 10");
		offers(DC_FEATURE_AWAY, false);
		has(page, "Pixel 10", "Your phone is not nearby", false, true, __LINE__);
		link_is(DC_PHONE_CONNECTED, "{time/clock.hour} @time.hm");
		offers(DC_FEATURE_READY, false);
		has(page, "{time/clock.hour} @time.hm", "Connected", true, true, __LINE__);
		by_features(page);
		rings(page);
		unpairs(page);
		go_back(pm_page_host(base), page, "pm: close S:system/preferences/phone.xml");
	}
	settings_desc.system->leave();
	pm_unwind();
	pm_page_drop(base);
}

void test_phone(void)
{
	lv_mem_monitor_t before, after;

	publish_language("en");
	s_ex = dc_exec_create(kick, NULL);
	CHECK(s_ex != NULL);
	if (!s_ex)
		return;
	CHECK_EQ(dc_command_handle(&dc_phone_pair_reply, s_ex, on_pair_reply, NULL), DC_OK);
	CHECK_EQ(dc_command_handle(&dc_phone_locate_stop, s_ex, on_locate_stop, NULL), DC_OK);
	CHECK_EQ(dc_command_handle(&dc_phone_find, s_ex, on_find, NULL), DC_OK);
	CHECK_EQ(dc_command_handle(&dc_phone_forget, s_ex, on_forget, NULL), DC_OK);
	screen(DC_SCREEN_ON);
	phone_panel_start();
	pairing(DC_PAIRING_IDLE, 0);
	locating(0, 0);
	none(__LINE__);

	pairings();
	counts();
	dark();
	searches();
	/* Shown and gone again, a panel has left nothing in LVGL's memory */
	for (int round = 0; round < 2; round++) {
		lv_mem_monitor(&before);
		pairing(DC_PAIRING_ASKING, 9);
		CHECK(panel("number") != NULL);
		pairing(DC_PAIRING_IDLE, 0);
		none(__LINE__);
		lv_mem_monitor(&after);
	}
	CHECK_EQ(after.used_cnt, before.used_cnt);
	settings_page();
}
