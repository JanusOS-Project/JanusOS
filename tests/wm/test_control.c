// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * wm tests: the side key and the control center (docs/architecture/control-center.md), on all of
 * window management as the firmware starts it, with Settings in the catalog. The test is the
 * services: it publishes what they would, takes their commands on an executor of its own, and
 * answers well, badly, late or not at all.
 *
 * First which layer takes the side key, one after the other, and that a question stays one,
 * whenever it comes; then every way out of the center from everything it can be at, after which the
 * pages are as they were and no picture is left; and then its buttons and pages, also without room
 * for them.
 */
#include "harness.h"
#include "panel.h"
#include "settings_pages.h"

#include "control/control.h"
#include "datacenter/datacenter.h"
#include "datacenter/topics/haptics.h"
#include "datacenter/topics/health.h"
#include "datacenter/topics/phone.h"
#include "datacenter/topics/power.h"
#include "datacenter/topics/quiet.h"
#include "datacenter/topics/settings.h"
#include "datacenter/topics/system.h"
#include "datacenter/topics/time.h"
#include "gui/blur.h"
#include "gui/compositor.h"
#include "gui/gui.h"
#include "gui/motion.h"
#include "gui/preload.h"
#include "gui/still.h"
#include "gui/transition.h"
#include "overlay/battery.h"
#include "overlay/notice.h"
#include "osal/mem.h"
#include "wm/display.h"
#include "wm/face.h"
#include "wm/input.h"
#include "wm/launcher.h"
#include "wm/layer.h"
#include "wm/navigation.h"
#include "wm/page_manager.h"
#include "wm/power.h"
#include "wm/root.h"
#include "wm/wm.h"

#include <string.h>

static const struct root_entry s_strip[] = {
	ROOT_SYS(&face_page), ROOT_APP("hello0"), ROOT_APP("hello1"),
	ROOT_APP("hello2"),   ROOT_APP("hello3"),
};

/* The services' side of the commands */
static dc_exec_t s_ex;
static struct {
	/* How many of each came, and the last one's value and call */
	unsigned int quiet, haptics, saver, find, display, replies, stops;
	int choice, vibrate, save, seconds, brightness, accept;
	dc_call_t call;
	/* Answered at once with this, or not before the test does */
	bool waits;
	int status;
	/* What quiet/choices answers */
	int choices_rc;
	struct dc_quiet_choices choices;
} s_svc;

static void kick(void *user)
{
	(void)user;
}

static void publish_haptics(bool on)
{
	const struct dc_settings_haptics h = { .on = on };

	CHECK_EQ(dc_publish(&dc_settings_haptics, &h, sizeof(h)), DC_OK);
}

static void publish_saver(bool on, bool available)
{
	const struct dc_power_saver s = { .on = on, .available = available };

	CHECK_EQ(dc_publish(&dc_power_saver, &s, sizeof(s)), DC_OK);
}

static void publish_quiet(uint8_t look, uint8_t day, uint16_t minute)
{
	const struct dc_quiet_now q = {
		.on = look == DC_QUIET_ON, .look = look, .day = day, .minute = minute
	};

	CHECK_EQ(dc_publish(&dc_quiet_now, &q, sizeof(q)), DC_OK);
}

static void publish_ring(uint8_t ring)
{
	const struct dc_phone_features f = { .ring = ring, .update = ring == DC_FEATURE_MISSING };

	CHECK_EQ(dc_publish(&dc_phone_features, &f, sizeof(f)), DC_OK);
}

/* A phone asks to be paired with, and where that is */
static void publish_pairing(uint8_t state)
{
	const struct dc_phone_pairing p = {
		.state = state,
		.number = 7,
		.until_ms = state == DC_PAIRING_ASKING ? osal_time_ms() + 30000 : 0,
	};

	CHECK_EQ(dc_publish(&dc_phone_pairing, &p, sizeof(p)), DC_OK);
}

static void publish_locate(bool on)
{
	const struct dc_phone_locate l = { .on = on, .until_ms = on ? osal_time_ms() + 60000 : 0 };

	CHECK_EQ(dc_publish(&dc_phone_locate, &l, sizeof(l)), DC_OK);
}

static void publish_sat(void)
{
	const struct dc_health_sat s = { .minutes = 60 };

	CHECK_EQ(dc_publish(&dc_health_sat, &s, sizeof(s)), DC_OK);
}

static void publish_screen(uint8_t state)
{
	const struct dc_system_screen s = { .state = state };

	CHECK_EQ(dc_publish(&dc_system_screen, &s, sizeof(s)), DC_OK);
}

static void publish_battery(uint8_t percent, uint8_t level)
{
	const struct dc_power_battery b = { .percent = percent,
					    .supply = DC_SUPPLY_BATTERY,
					    .level = level };

	CHECK_EQ(dc_publish(&dc_power_battery, &b, sizeof(b)), DC_OK);
}

static void publish_time(uint8_t hour, uint8_t minute)
{
	const struct dc_time_clock t = { .year = 2026,
					 .month = 12,
					 .day = 23,
					 .weekday = 3,
					 .hour = hour,
					 .minute = minute,
					 .minute_uptime_ms = osal_time_ms() };

	CHECK_EQ(dc_publish(&dc_time_clock, &t, sizeof(t)), DC_OK);
}

static void publish_locale(const char *language, bool hour12)
{
	struct dc_settings_locale l = { .hour12 = hour12 };

	strncpy(l.language, language, sizeof(l.language) - 1);
	CHECK_EQ(dc_publish(&dc_settings_locale, &l, sizeof(l)), DC_OK);
}

static void answer(dc_call_t call)
{
	if (s_svc.waits)
		s_svc.call = call;
	else
		dc_reply(call, s_svc.status, NULL);
}

static void on_quiet(dc_call_t call, const void *args, void *user)
{
	(void)user;
	s_svc.quiet++;
	s_svc.choice = ((const struct dc_quiet_set *)args)->choice;
	if (!s_svc.waits && s_svc.status == DC_OK)
		publish_quiet(s_svc.choice == DC_QUIET_SET_OFF ? DC_QUIET_OFF : DC_QUIET_ON,
			      s_svc.choice == DC_QUIET_SET_HOUR ? DC_QUIET_TODAY : DC_QUIET_NEVER,
			      11 * 60 + 5);
	answer(call);
}

static void on_haptics(dc_call_t call, const void *args, void *user)
{
	const struct dc_settings_haptics_set *set = args;

	(void)user;
	s_svc.haptics++;
	CHECK_EQ(set->mask, 1u << DC_HAPTICS_ON);
	s_svc.vibrate = set->v.on;
	if (!s_svc.waits && s_svc.status == DC_OK)
		publish_haptics(set->v.on);
	answer(call);
}

static void on_saver(dc_call_t call, const void *args, void *user)
{
	const struct dc_power_saver_set *set = args;

	(void)user;
	s_svc.saver++;
	CHECK_EQ(set->mask, 1u << DC_SAVER_ON);
	s_svc.save = set->v.on;
	if (!s_svc.waits && s_svc.status == DC_OK)
		publish_saver(set->v.on, true);
	answer(call);
}

static void on_find(dc_call_t call, const void *args, void *user)
{
	(void)user;
	s_svc.find++;
	s_svc.seconds = ((const struct dc_phone_find *)args)->seconds;
	answer(call);
}

static void on_pair_reply(dc_call_t call, const void *args, void *user)
{
	(void)user;
	s_svc.replies++;
	s_svc.accept = ((const struct dc_phone_pair_reply *)args)->accept;
	dc_reply(call, DC_OK, NULL);
}

static void on_locate_stop(dc_call_t call, const void *args, void *user)
{
	(void)args;
	(void)user;
	s_svc.stops++;
	dc_reply(call, DC_OK, NULL);
}

static void publish_brightness(int percent)
{
	const struct dc_settings_display d = { .brightness = (uint8_t)percent, .raise_to_wake = 1 };

	CHECK_EQ(dc_publish(&dc_settings_display, &d, sizeof(d)), DC_OK);
}

static void on_display(dc_call_t call, const void *args, void *user)
{
	const struct dc_settings_display_set *set = args;

	(void)user;
	s_svc.display++;
	CHECK_EQ(set->mask, 1u << DC_DISPLAY_BRIGHTNESS);
	s_svc.brightness = set->v.brightness;
	if (!s_svc.waits && s_svc.status == DC_OK)
		publish_brightness(set->v.brightness);
	answer(call);
}

static unsigned int s_felt;

static void on_play(dc_call_t call, const void *args, void *user)
{
	(void)args;
	(void)user;
	s_felt++;
	dc_reply(call, DC_OK, NULL);
}

static int give_choices(const void *key, void *buf, size_t size, size_t *len, void *user)
{
	(void)key;
	(void)user;
	if (s_svc.choices_rc != DC_OK)
		return s_svc.choices_rc;
	CHECK_EQ(size, sizeof(s_svc.choices));
	memcpy(buf, &s_svc.choices, sizeof(s_svc.choices));
	*len = sizeof(s_svc.choices);
	return DC_OK;
}

/* The gui's loop and window management's for so long, and the services */
static void go(uint32_t ms)
{
	for (uint32_t from = osal_time_ms(); osal_time_ms() - from < ms;) {
		osal_sleep_ms(4);
		gui_step();
		wm_poll();
		dc_exec_run(s_ex);
	}
}

static const char *top(void)
{
	const struct layer *l = layer_top();

	return l ? l->name : "none";
}

static void on_top(const char *name, unsigned int line)
{
	if (strcmp(top(), name)) {
		printf("  FAIL %s:%u: %s is on top, not %s\n", __FILE__, line, top(), name);
		test_failures++;
	}
}

static bool side(void)
{
	static const struct wm_input press = { .kind = WM_INPUT_SIDE_PRESS };

	return wm_input(&press);
}

static bool crown(void)
{
	static const struct wm_input press = { .kind = WM_INPUT_CROWN_PRESS };

	return wm_input(&press);
}

static bool turn(int steps)
{
	const struct wm_input ev = { .kind = WM_INPUT_CROWN_TURN,
				     .steps = steps,
				     .phases = steps * WM_CROWN_DETENT };

	return wm_input(&ev);
}

/* A tap there, and what it leads to */
static void touch(int32_t x, int32_t y)
{
	finger(0, x, y, true);
	go(60);
	finger(0, x, y, false);
	go(10);
}

/* Something of the center's page that is there, by its name: another page may have the same */
static lv_obj_t *find(const char *name)
{
	lv_obj_t *screen = lv_screen_active(), *obj = NULL;

	for (uint32_t i = 0; i < lv_obj_get_child_count(screen) && !obj; i++) {
		lv_obj_t *box = lv_obj_get_child(screen, (int32_t)i);

		if (!lv_obj_is_hidden(box))
			obj = lv_obj_find_by_name(box, name);
	}
	if (!obj) {
		printf("  FAIL: nothing is called %s\n", name);
		test_failures++;
	}
	return obj;
}

static void touch_on(const char *name)
{
	lv_obj_t *obj = find(name);
	lv_area_t at;

	if (!obj)
		return;
	lv_obj_get_coords(obj, &at);
	touch((at.x1 + at.x2) / 2, (at.y1 + at.y2) / 2);
}

/* The same on the page in front, under the center */
static void touch_in(const char *name)
{
	lv_obj_t *obj = lv_obj_find_by_name(layer_screen(), name);
	lv_area_t at;

	CHECK(obj != NULL);
	if (!obj)
		return;
	lv_obj_get_coords(obj, &at);
	touch((at.x1 + at.x2) / 2, (at.y1 + at.y2) / 2);
}

/* The center at rest with its buttons */
static void opened(unsigned int line)
{
	for (int i = 0; i < 300 && !control_shown(); i++)
		go(5);
	on_top("control", line);
	CHECK(control_shown() && lv_screen_active() != layer_screen());
}

/* It is gone, whatever came of it, and nothing of it is left */
static void gone(const char *name, unsigned int line)
{
	for (int i = 0; i < 300 && (lv_screen_active() != layer_screen() || tr_busy()); i++)
		go(5);
	on_top(name, line);
	CHECK(lv_screen_active() == layer_screen() && !control_shown());
	CHECK_EQ(wm_display_brightness(40), 40);
}

static void open_center(void)
{
	CHECK(side());
	opened(__LINE__);
}

/* ---------------------------------------------------------------- the key */

/* That comes up, of what has been published */
static void comes(const char *name, unsigned int line)
{
	for (int i = 0; i < 400 && strcmp(top(), name); i++)
		go(5);
	on_top(name, line);
	/* And has moved to its place */
	go(400);
}

/* A press of the side key, as a finger makes it, leaves what waits for an answer: it is there as
 * it was, and nobody has been told anything */
static void stays(const char *name, unsigned int line)
{
	const lv_obj_t *view = lv_obj_get_child(lv_layer_top(), 0);
	const lv_obj_t *screen = lv_screen_active();
	unsigned int saver = s_svc.saver, replies = s_svc.replies, stops = s_svc.stops;
	int before = test_failures;

	on_top(name, line);
	for (int i = 0; i < 2; i++) {
		wm_side_key(true);
		go(120);
		CHECK(!side());
		wm_side_key(false);
		go(i ? 900 : 5);
		on_top(name, line);
	}
	CHECK(view && lv_obj_get_child(lv_layer_top(), 0) == view);
	CHECK(lv_screen_active() == screen && !tr_busy());
	CHECK(s_svc.saver == saver && s_svc.replies == replies && s_svc.stops == stops);
	if (test_failures != before)
		printf("  at %s, line %u\n", name, line);
}

/* A press of the side key closes what is there, or has the center come and go over it */
static void closes(const char *name, const char *under, unsigned int line)
{
	on_top(name, line);
	CHECK(side());
	go(600);
	on_top(under, line);
	CHECK(!control_shown());
}

static void covers(const char *name, unsigned int line)
{
	on_top(name, line);
	CHECK(side());
	opened(line);
	CHECK(side());
	gone(name, line);
}

static void swipe_to(int32_t dx)
{
	swipe(dx < 0 ? 360 : 50, 250, dx, 0, 6, 16, false);
	go(900);
}

/* From the menu to the face, by one press wherever its grid is */
static void home(void)
{
	if (!strcmp(top(), "launcher")) {
		CHECK(crown());
		go(1200);
	}
	on_top("root", __LINE__);
}

static void keys(void)
{
	/* The face, and an application beside it */
	covers("root", __LINE__);
	swipe_to(-300);
	CHECK_EQ(root_index(), 1);
	covers("root", __LINE__);
	CHECK_EQ(root_index(), 1);
	swipe_to(300);

	/* The menu, at rest and on its way there: it is open under the center then */
	CHECK(crown());
	go(1500);
	covers("launcher", __LINE__);
	CHECK(crown());
	go(1200);
	on_top("root", __LINE__);
	CHECK(crown());
	go(30);
	CHECK(launcher_animating());
	covers("launcher", __LINE__);
	/* And on its way back, before the face has its picture and after */
	for (int i = 0; i < 4; i++) {
		static const uint32_t after[] = { 0, 4, 64, 124 };

		CHECK(crown());
		go(after[i]);
		CHECK(launcher_animating());
		CHECK(side());
		opened(__LINE__);
		CHECK(side());
		gone("root", __LINE__);
		CHECK(crown());
		go(1500);
		on_top("launcher", __LINE__);
	}
	home();

	/* An application launched from the menu */
	CHECK(crown());
	go(1500);
	touch(205 + 88, 247);
	go(1500);
	covers("launched", __LINE__);
	CHECK(crown());
	go(1200);
	on_top("launcher", __LINE__);
	home();

	/* The faces to choose from */
	CHECK_EQ(picker_open(), 0);
	go(1500);
	closes("picker", "root", __LINE__);

	/* An alert, over the face and over the center, which stays */
	publish_sat();
	comes("alert", __LINE__);
	closes("alert", "root", __LINE__);
	open_center();
	publish_sat();
	comes("alert", __LINE__);
	CHECK(side());
	go(300);
	opened(__LINE__);
	CHECK(side());
	gone("root", __LINE__);
	/* It comes while the key is down: whoever pressed has not seen it, and the next one has */
	wm_side_key(true);
	publish_sat();
	comes("alert", __LINE__);
	CHECK(!side());
	wm_side_key(false);
	go(300);
	on_top("alert", __LINE__);
	closes("alert", "root", __LINE__);
	/* A notice is no layer and stays */
	CHECK_EQ(notice_show("@control.failed"), 0);
	go(100);
	covers("root", __LINE__);
	go(1500);
}

/* What waits for an answer, over the face and over the open center: a press of the side key neither
 * answers it nor loses it, and the crown answers as ever. Do Not Disturb holds back none of it, but
 * a reminder (docs/architecture/quiet.md) */
static void questions(void)
{
	publish_quiet(DC_QUIET_ON, DC_QUIET_NEVER, 0);
	publish_sat();
	go(1500);
	on_top("root", __LINE__);
	for (int over = 0; over < 2; over++) {
		const char *under = over ? "control" : "root";
		unsigned int n = s_svc.replies, felt = s_felt;

		if (over)
			open_center();
		/* A number to compare: asked, on its way after a yes, and just done */
		publish_pairing(DC_PAIRING_ASKING);
		comes("phone", __LINE__);
		CHECK_EQ(s_felt, felt + 1);
		stays("phone", __LINE__);
		tap(lv_layer_top(), "allow");
		go(20);
		CHECK(s_svc.replies == n + 1 && s_svc.accept == 1);
		publish_pairing(DC_PAIRING_WAITING);
		go(20);
		stays("phone", __LINE__);
		publish_pairing(DC_PAIRING_DONE);
		go(20);
		stays("phone", __LINE__);
		publish_pairing(DC_PAIRING_IDLE);
		go(600);
		on_top(under, __LINE__);
		publish_pairing(DC_PAIRING_ASKING);
		comes("phone", __LINE__);
		stays("phone", __LINE__);
		CHECK(crown());
		go(20);
		CHECK(s_svc.replies == n + 2 && s_svc.accept == 0);
		publish_pairing(DC_PAIRING_IDLE);
		go(600);
		on_top(under, __LINE__);

		/* The search for the watch */
		n = s_svc.stops;
		felt = s_felt;
		publish_locate(true);
		comes("phone", __LINE__);
		CHECK(s_felt > felt);
		stays("phone", __LINE__);
		CHECK(crown());
		go(20);
		CHECK_EQ(s_svc.stops, n + 1);
		publish_locate(false);
		go(600);
		on_top(under, __LINE__);

		/* The battery: asked for, with an offer, and with a warning */
		battery_open();
		comes("battery", __LINE__);
		stays("battery", __LINE__);
		CHECK(crown());
		publish_battery(15, DC_BATTERY_LOW);
		comes("battery", __LINE__);
		stays("battery", __LINE__);
		CHECK(crown());
		publish_battery(5, DC_BATTERY_CRITICAL);
		comes("battery", __LINE__);
		stays("battery", __LINE__);
		CHECK(crown());
		publish_battery(86, DC_BATTERY_OK);
		go(600);
		on_top(under, __LINE__);

		/* Whether to turn the watch off or start it again */
		CHECK_EQ(wm_power_open(), 0);
		comes("power", __LINE__);
		stays("power", __LINE__);
		CHECK(crown());
		go(600);
		on_top(under, __LINE__);
		if (over) {
			opened(__LINE__);
			CHECK(side());
			gone("root", __LINE__);
		}
	}
	publish_quiet(DC_QUIET_OFF, DC_QUIET_NEVER, 0);
}

/* From the press to the sheet's start, in ms */
static uint32_t starts(void)
{
	uint32_t from = osal_time_ms();

	CHECK(side());
	while (!tr_busy() && osal_time_ms() - from < 1000)
		go(1);
	CHECK(tr_busy());
	return osal_time_ms() - from;
}

/* The light of the ground behind the buttons, all of it */
static int32_t ground_light(void)
{
	const lv_draw_buf_t *ground =
		lv_obj_get_style_bg_image_src(lv_obj_get_child(lv_screen_active(), 0), 0);
	int32_t sum = 0;

	CHECK(ground != NULL);
	for (uint32_t y = 0; ground && y < ground->header.h; y++) {
		const uint16_t *row =
			(const uint16_t *)(ground->data + (size_t)y * ground->header.stride);

		for (uint32_t x = 0; x < ground->header.w; x++)
			sum += (row[x] >> 11) + (row[x] >> 6 & 31) + (row[x] & 31);
	}
	return sum;
}

/* Something of the page's that never stops, as the flower of Breathe */
static struct {
	lv_obj_t *obj;
	struct gui_motion motion;
	unsigned int frames;
} s_turns;

static void on_frame(void *unused, int32_t now, bool final)
{
	(void)unused;
	(void) final;
	s_turns.frames++;
	lv_obj_set_y(s_turns.obj, now / 8 % 200);
}

/* It moves, and counts as that */
static void turns_on(unsigned int line)
{
	unsigned int before = s_turns.frames;

	go(200);
	if (s_turns.frames < before + 4 || !gui_motion_busy()) {
		printf("  FAIL %s:%u: the page stands still\n", __FILE__, line);
		test_failures++;
	}
}

/* What moves on the page stands still from the press to the first frame of the sheet, which comes
 * as soon as over a page at rest, and goes on after each end that has */
static void stands_still(void)
{
	uint32_t rests, moves;
	unsigned int before;

	go(2000);
	rests = starts();
	opened(__LINE__);
	CHECK(side());
	gone("root", __LINE__);
	s_turns.obj = lv_obj_create(layer_screen());
	lv_obj_remove_style_all(s_turns.obj);
	lv_obj_set_size(s_turns.obj, 200, 200);
	lv_obj_set_style_bg_opa(s_turns.obj, LV_OPA_COVER, 0);
	CHECK(gui_motion_run(&s_turns.motion, on_frame, NULL));
	turns_on(__LINE__);

	before = s_turns.frames;
	moves = starts();
	CHECK_EQ(s_turns.frames, before);
	printf("the sheet starts after %u ms, over what moves after %u ms\n", (unsigned)rests,
	       (unsigned)moves);
	CHECK(moves <= rests + 60);
	opened(__LINE__);
	turns_on(__LINE__);
	CHECK(side());
	gone("root", __LINE__);
	turns_on(__LINE__);
	/* It does so from the key down on, while all is made ready: with it moving each step waits
	 * for a frame, and the press finds half of it. For as long as the key is held after that it
	 * goes on */
	wm_side_key(true);
	go(8);
	CHECK(!gui_motion_busy());
	go(300);
	turns_on(__LINE__);
	CHECK(side());
	wm_side_key(false);
	opened(__LINE__);
	CHECK(side());
	gone("root", __LINE__);
	/* A key that comes up without a press */
	wm_side_key(true);
	go(8);
	CHECK(!gui_motion_busy());
	wm_side_key(false);
	turns_on(__LINE__);
	/* Closed before it has come */
	CHECK(side());
	CHECK(!gui_motion_busy());
	CHECK(side());
	gone("root", __LINE__);
	turns_on(__LINE__);
	/* Dark before it has come, and dark as it is about to go */
	CHECK(side());
	publish_screen(DC_SCREEN_OFF);
	go(20);
	publish_screen(DC_SCREEN_ON);
	gone("root", __LINE__);
	turns_on(__LINE__);
	open_center();
	CHECK(side());
	publish_screen(DC_SCREEN_OFF);
	go(20);
	publish_screen(DC_SCREEN_ON);
	gone("root", __LINE__);
	turns_on(__LINE__);

	gui_motion_stop(&s_turns.motion);
	lv_obj_delete(s_turns.obj);
	go(100);
}

/* While the key is down all is made ready unseen, for the press as it comes up to move at once. A
 * press without that, and a key held for something else, are as good */
static void readies(void)
{
	struct osal_heap_stats heap;
	int32_t face, menu, light;
	uint32_t cold, ready;
	size_t used;

	/* The launcher keeps a picture of its own from the first time on */
	CHECK(crown());
	go(1500);
	home();
	go(2000);
	cold = starts();
	opened(__LINE__);
	CHECK(side());
	gone("root", __LINE__);
	wm_side_key(true);
	go(120);
	on_top("root", __LINE__);
	CHECK(lv_screen_active() == layer_screen() && !tr_busy());
	ready = starts();
	wm_side_key(false);
	opened(__LINE__);
	printf("the sheet starts %u ms after the press, %u ms with the key down before\n",
	       (unsigned)cold, (unsigned)ready);
	CHECK(ready * 3 <= cold);
	CHECK(side());
	gone("root", __LINE__);
	go(2000);
	CHECK_EQ(osal_heap_stats(&heap), 0);
	used = heap.used;

	/* Up without a press: nothing has been, and the next press begins anew */
	wm_side_key(true);
	go(120);
	wm_side_key(false);
	go(600);
	on_top("root", __LINE__);
	open_center();
	face = ground_light();
	CHECK(side());
	gone("root", __LINE__);
	/* What is under it is another page by the time of the press, on its way or there already:
	 * the ground is of that */
	wm_side_key(true);
	go(120);
	CHECK(crown());
	go(60);
	CHECK(side());
	wm_side_key(false);
	opened(__LINE__);
	menu = ground_light();
	CHECK(LV_ABS(menu - face) > face / 8);
	CHECK(side());
	gone("launcher", __LINE__);
	home();
	wm_side_key(true);
	go(120);
	CHECK(crown());
	go(1500);
	CHECK(side());
	wm_side_key(false);
	opened(__LINE__);
	light = ground_light();
	printf("the ground's light: %d over the face, %d over the menu, %d\n", (int)face, (int)menu,
	       (int)light);
	CHECK(LV_ABS(light - menu) < LV_ABS(light - face));
	CHECK(side());
	gone("launcher", __LINE__);
	home();
	/* The screen goes dark over it */
	wm_side_key(true);
	go(120);
	publish_screen(DC_SCREEN_OFF);
	go(20);
	on_top("root", __LINE__);
	publish_screen(DC_SCREEN_ON);
	go(20);
	wm_side_key(false);
	open_center();
	CHECK(side());
	gone("root", __LINE__);
	/* The key is held: the power menu comes, and there is nothing more to be made ready */
	wm_side_key(true);
	go(120);
	CHECK_EQ(wm_power_open(), 0);
	wm_side_key(false);
	go(300);
	on_top("power", __LINE__);
	wm_power_close();
	go(2000);
	on_top("root", __LINE__);
	CHECK_EQ(osal_heap_stats(&heap), 0);
	CHECK(heap.used <= used + 4096);
}

/* Whether the center has come, or gone, with a motion */
static bool sheet_moves(void)
{
	bool up = lv_screen_active() == layer_screen(), moved = false;

	CHECK(side());
	for (int i = 0;
	     i < 300 && (up ? !control_shown() : lv_screen_active() != layer_screen() || tr_busy());
	     i++) {
		go(5);
		moved |= tr_busy();
	}
	return moved;
}

/* The heap with room for the ground and the two pictures of a motion, and little else: what each
 * time leaves is good for the next */
static void little_memory(void)
{
	enum {
		PICTURE = PANEL_W * PANEL_H * 2,
		/* What a page's text and images take meanwhile */
		BESIDES = 48 * 1024,
	};
	void *held[32], *room, *more;
	unsigned int n = 0, others;

	/* The pictures of the pages go, for the hole to be in one piece. Any others, such as the
	 * launcher's, make way for those of a motion: they are room as well */
	gui_still_pages(NULL, 0);
	others = gui_surface_bytes() / PICTURE;
	CHECK(others < 2);
	room = osal_malloc((3 - others) * PICTURE + BESIDES);
	CHECK(room != NULL);
	/* Twice, as the face picker gives its pictures back once room is short */
	for (int i = 0; i < 2; i++) {
		for (size_t size = 2 * PICTURE; size >= BESIDES; size /= 2) {
			while (n < DC_ARRAY_SIZE(held) && (held[n] = osal_malloc(size)) != NULL)
				n++;
		}
		picker_trim();
	}
	CHECK(n < DC_ARRAY_SIZE(held));
	osal_free(room);
	for (int i = 0; i < 4; i++) {
		if (!sheet_moves() || !sheet_moves()) {
			printf("  FAIL %s:%d: without a motion, time %d\n", __FILE__, __LINE__, i);
			test_failures++;
		}
		gone("root", __LINE__);
		go(1000);
	}
	/* With less it comes and goes without one, and says so */
	gui_still_pages(NULL, 0);
	more = osal_malloc(PICTURE);
	CHECK(more != NULL);
	test_log_watch("sheet: no motion");
	CHECK(!sheet_moves());
	opened(__LINE__);
	CHECK_EQ(test_log_hits, 1);
	CHECK(!sheet_moves());
	gone("root", __LINE__);
	CHECK_EQ(test_log_hits, 2);
	/* A finger from below sees nothing move, and has it come, or not, as it lets go */
	for (int far = 1; far >= 0; far--) {
		finger(0, 205, PANEL_H - 5, true);
		go(400);
		for (int i = 1; i <= 8; i++) {
			finger(0, 205, PANEL_H - 5 - i * (far ? 40 : 15), true);
			go(60);
			CHECK(lv_screen_active() == layer_screen() && !control_shown());
		}
		finger(0, 205, PANEL_H - 5 - 8 * (far ? 40 : 15), false);
		go(20);
		CHECK_EQ(control_shown(), far != 0);
		CHECK_EQ(test_log_hits, far ? 3 : 5);
		if (far)
			CHECK(!sheet_moves());
		gone("root", __LINE__);
	}
	test_log_watch(NULL);
	osal_free(more);
	while (n)
		osal_free(held[--n]);
}

/* ---------------------------------------------------------------- the ways out */

/* What the center may be at when something ends it */
enum at {
	PRESSED,
	COMING,
	THERE,
	GOING,
	PULLED,
	PAGE_COMING,
	PAGE,
	PAGE_GOING,
	LIT,
	/* A finger at the lower edge of the face: there, and with the center drawn up */
	NEAR,
	DRAWN,
	STATES,
};

static const char *const at_names[STATES] = {
	"pressed", "coming",	 "there",      "going", "pulled",   "page coming",
	"page",	   "page going", "flashlight", "near",	"drawn up",
};

static void get_to(enum at at)
{
	if (at == NEAR || at == DRAWN) {
		finger(0, 200, PANEL_H - 5, true);
		go(300);
		for (int y = PANEL_H - 5; at == DRAWN && y > PANEL_H - 160; y -= 20) {
			finger(0, 200, y, true);
			go(16);
		}
		on_top(at == DRAWN ? "control" : "root", __LINE__);
		CHECK_EQ(tr_busy(), at == DRAWN);
		return;
	}
	CHECK(side());
	if (at == PRESSED) {
		go(1);
		return;
	}
	if (at == COMING) {
		for (int i = 0; i < 100 && !tr_busy(); i++)
			go(2);
		go(100);
		CHECK(tr_busy());
		return;
	}
	opened(__LINE__);
	switch (at) {
	case GOING:
		CHECK(side());
		for (int i = 0; i < 100 && !tr_busy(); i++)
			go(2);
		go(100);
		CHECK(tr_busy());
		break;
	case PULLED:
		swipe(200, 150, 0, 150, 6, 16, true);
		go(20);
		CHECK(!control_shown());
		break;
	case PAGE_COMING:
	case PAGE:
	case PAGE_GOING:
		touch_on("brightness");
		for (int i = 0; i < 100 && !tr_busy(); i++)
			go(2);
		if (at == PAGE_COMING)
			break;
		go(700);
		on_top("control_brightness", __LINE__);
		if (at == PAGE)
			break;
		CHECK(crown());
		go(60);
		CHECK(tr_busy());
		break;
	case LIT:
		touch_on("light");
		go(900);
		on_top("control_light", __LINE__);
		CHECK_EQ(wm_display_brightness(40), 100);
		break;
	default:
		break;
	}
}

/* A question that comes with the center at anything has the screen, soon and until it is answered.
 * It is not lost for the center, nor the center for it once it is open */
static void asked(void)
{
	for (int at = 0; at < STATES; at++) {
		unsigned int n = s_svc.replies;
		int before = test_failures;

		get_to(at);
		publish_pairing(DC_PAIRING_ASKING);
		go(20);
		/* It waits for the finger, that has drawn the center all the way up here */
		finger(0, 0, 0, false);
		comes("phone", __LINE__);
		CHECK_EQ(wm_display_brightness(40), 40);
		stays("phone", __LINE__);
		CHECK_EQ(s_svc.replies, n);
		CHECK(crown());
		go(20);
		CHECK(s_svc.replies == n + 1 && s_svc.accept == 0);
		publish_pairing(DC_PAIRING_IDLE);
		go(900);
		/* Right after the press either can be there first */
		if (at == GOING || at == NEAR)
			on_top("root", __LINE__);
		else if (at != PRESSED)
			CHECK(control_shown());
		if (control_shown())
			CHECK(side());
		gone("root", __LINE__);
		if (test_failures != before)
			printf("  asked while %s\n", at_names[at]);
	}

	/* The flashlight has the screen for itself, and the power menu is on its way over it: the
	 * question comes after that menu, and the light goes for it */
	get_to(LIT);
	CHECK_EQ(wm_power_open(), 0);
	publish_pairing(DC_PAIRING_ASKING);
	comes("power", __LINE__);
	wm_power_close();
	comes("phone", __LINE__);
	CHECK_EQ(wm_display_brightness(40), 40);
	CHECK(crown());
	publish_pairing(DC_PAIRING_IDLE);
	go(900);
	opened(__LINE__);
	CHECK(side());
	gone("root", __LINE__);
}

/* The same while the center's own pages have to be built first, as after a change of the language:
 * one panel is built at a time, and the question's goes first. The center does not open then */
static void asked_early(void)
{
	/* The press just before the question, just after it, and the page of an open center */
	for (int round = 0; round < 3; round++) {
		int before = test_failures;

		if (round == 2)
			open_center();
		publish_locale(round & 1 ? "en" : "zh", false);
		if (round == 1)
			publish_pairing(DC_PAIRING_ASKING);
		go(10);
		if (round == 2)
			touch_on("brightness");
		else
			(void)side();
		if (round != 1)
			publish_pairing(DC_PAIRING_ASKING);
		comes("phone", __LINE__);
		stays("phone", __LINE__);
		CHECK(crown());
		publish_pairing(DC_PAIRING_IDLE);
		go(900);
		if (round == 2)
			CHECK(side());
		gone("root", __LINE__);
		publish_locale("en", false);
		go(3000);
		if (test_failures != before)
			printf("  asked early, round %d\n", round);
	}
}

/* From everything it can be at, the dark ends it at once, and the pages are there as the screen
 * lights; and nothing it has taken is left */
static void darkens(void)
{
	struct osal_heap_stats heap;
	size_t used = 0;

	for (int round = 0; round < 2; round++) {
		for (int at = 0; at < STATES; at++) {
			int before = test_failures;

			get_to(at);
			publish_screen(DC_SCREEN_OFF);
			go(20);
			finger(0, 0, 0, false);
			on_top("root", __LINE__);
			CHECK(lv_screen_active() == layer_screen());
			CHECK(!tr_busy() && !control_shown());
			CHECK_EQ(wm_display_brightness(40), 40);
			publish_screen(DC_SCREEN_ON);
			go(1500);
			on_top("root", __LINE__);
			if (test_failures != before)
				printf("  dark while %s\n", at_names[at]);
		}
		CHECK_EQ(osal_heap_stats(&heap), 0);
		if (round)
			CHECK_EQ(heap.used, used);
		used = heap.used;
	}
}

static void ways_out(void)
{
	/* The side key: before there is anything to see, on its way up, and at rest */
	get_to(PRESSED);
	CHECK(side());
	gone("root", __LINE__);
	get_to(COMING);
	CHECK(side());
	CHECK(lv_screen_active() == layer_screen());
	gone("root", __LINE__);
	/* On its way down it comes back */
	get_to(GOING);
	CHECK(side());
	opened(__LINE__);
	/* The crown, from there and on the way up */
	CHECK(crown());
	gone("root", __LINE__);
	get_to(COMING);
	CHECK(crown());
	gone("root", __LINE__);
	/* On the way down the crown is for what is under it already: the menu opens */
	get_to(GOING);
	CHECK(crown());
	go(1500);
	gone("launcher", __LINE__);
	home();

	/* A finger that pulls it down, all the way or a little, and one that goes up */
	open_center();
	swipe(200, 100, 0, 300, 8, 16, false);
	gone("root", __LINE__);
	open_center();
	swipe(200, 100, 0, 40, 8, 40, false);
	go(700);
	opened(__LINE__);
	/* There are more buttons than fit. The finger that goes up moves them, and one that goes
	 * down moves them back, and not the center */
	swipe(200, 300, 0, -120, 8, 16, false);
	go(1500);
	opened(__LINE__);
	CHECK(lv_obj_get_scroll_y(find("list")) > 40);
	swipe(200, 200, 0, 60, 8, 16, false);
	go(50);
	CHECK(lv_screen_active() != layer_screen());
	go(1500);
	opened(__LINE__);
	CHECK(turn(8));
	go(1500);
	CHECK(lv_obj_get_scroll_y(find("list")) > 40);
	CHECK(side());
	gone("root", __LINE__);
	/* It begins at its beginning the next time */
	open_center();
	CHECK_EQ(lv_obj_get_scroll_y(find("list")), 0);

	/* From a page: the crown and a finger from the edge lead to the buttons, the side key
	 * out */
	touch_on("brightness");
	go(900);
	on_top("control_brightness", __LINE__);
	CHECK(crown());
	go(700);
	opened(__LINE__);
	touch_on("brightness");
	go(900);
	swipe(4, 250, 300, 0, 8, 16, false);
	go(700);
	opened(__LINE__);
	touch_on("brightness");
	go(900);
	touch_on("back");
	go(700);
	opened(__LINE__);
	touch_on("brightness");
	go(900);
	CHECK(side());
	gone("root", __LINE__);

	/* The flashlight ends with any press or a tap, and the brightness with it at once */
	for (int i = 0; i < 3; i++) {
		get_to(LIT);
		CHECK_EQ(wm_display_next(false, false, 60000, 10000), DISPLAY_KEEP);
		if (i == 0)
			CHECK(side());
		else if (i == 1)
			CHECK(crown());
		else
			touch(200, 250);
		CHECK_EQ(wm_display_brightness(40), 40);
		go(700);
		opened(__LINE__);
		CHECK_EQ(wm_display_next(false, false, 60000, 10000), DISPLAY_TIMEOUT);
		CHECK(side());
		gone("root", __LINE__);
	}
	/* One that is forgotten ends by itself */
	get_to(LIT);
	go(181000);
	opened(__LINE__);
	CHECK_EQ(wm_display_brightness(40), 40);
	CHECK(side());
	gone("root", __LINE__);
	darkens();
}

/* ---------------------------------------------------------------- a finger from below */

#define EDGE CONFIG_JANUS_GESTURE_EDGE_PX
/* A finger may be seen first so far above the edge (wm/root/root.c) */
#define BELOW 120
#define CATCH CONFIG_JANUS_GESTURE_CATCH_MS
#define FRAME CONFIG_LV_DEF_REFR_PERIOD
/* Columns with something of the center in them, and frames */
#define COLUMNS 3
#define SHOTS	8

/* What is on the screen now, in a few columns */
static void columns(uint16_t out[COLUMNS][PANEL_H])
{
	static const int32_t at[COLUMNS] = { 60, 120, 290 };
	lv_draw_buf_t *shot = lv_snapshot_take(lv_screen_active(), LV_COLOR_FORMAT_RGB565);

	CHECK(shot != NULL);
	for (int i = 0; shot && i < COLUMNS; i++)
		for (int32_t y = 0; y < PANEL_H; y++)
			out[i][y] = *(uint16_t *)lv_draw_buf_goto_xy(shot, at[i], y);
	if (shot)
		lv_draw_buf_destroy(shot);
}

/* The ground of the open center is all there, though its rows are made only as they come into
 * sight: that of a picture of the face, blurred in one go. Nothing on the face has changed since */
static void check_ground(unsigned int line)
{
	static const struct gui_blur_look look = { .radius = 22, .light = 128, .colour = 346 };
	lv_obj_t *box = lv_obj_get_child(lv_screen_active(), 0);
	const lv_draw_buf_t *ground = box ? lv_obj_get_style_bg_image_src(box, 0) : NULL;
	lv_draw_buf_t *face = lv_snapshot_take(layer_screen(), LV_COLOR_FORMAT_RGB565);
	lv_draw_buf_t *want = lv_draw_buf_create(PANEL_W, PANEL_H, LV_COLOR_FORMAT_RGB565, 0);
	struct gui_blur_job job = { 0 };
	int32_t other = 0;

	CHECK(ground != NULL && face != NULL && want != NULL);
	if (ground && face && want && !gui_blur_start(&job, face, want, &look)) {
		while (gui_blur_step(&job) == 0) {
		}
		for (int32_t y = 0; y < PANEL_H; y++)
			other += memcmp(lv_draw_buf_goto_xy(ground, 0, y),
					lv_draw_buf_goto_xy(want, 0, y), PANEL_W * 2) != 0;
		CHECK_EQ(other, 0);
	}
	if (other)
		printf("  the ground, line %u\n", line);
	if (face)
		lv_draw_buf_destroy(face);
	if (want)
		lv_draw_buf_destroy(want);
}

/* How much of the center is there, in px from below, -1 if what is there is not its picture */
static int32_t drawn_up(uint16_t shot[COLUMNS][PANEL_H], uint16_t center[COLUMNS][PANEL_H])
{
	for (int32_t top = 0; top < PANEL_H; top++) {
		bool same = true;

		for (int i = 0; i < COLUMNS && same; i++)
			same = !memcmp(&shot[i][top], center[i], (PANEL_H - top) * 2);
		if (same)
			return PANEL_H - top;
	}
	return -1;
}

/* Up from below, slowly or not, for so many px; whether any of the center showed */
static bool up_from(int32_t y, int32_t px, uint32_t ms)
{
	bool any = false;

	finger(0, 205, y, true);
	for (int i = 1; i <= 8; i++) {
		go(ms);
		finger(0, 205, y - px * i / 8, true);
		any |= !strcmp(top(), "control");
	}
	go(ms);
	finger(0, 205, y - px, false);
	any |= !strcmp(top(), "control");
	return any;
}

/* Nothing of the center comes with a finger from below, and what is there stays */
static void not_there(const char *name, unsigned int line)
{
	on_top(name, line);
	CHECK(!up_from(PANEL_H - 8, 260, 16));
	go(900);
	on_top(name, line);
	CHECK(lv_screen_active() == layer_screen() || !strcmp(name, "control"));
}

/*
 * A finger as it is on a wrist. It comes over the rim, and the glass sees it `in` px above the edge
 * first. It goes `way` px up and `aside` across on a path that is not straight, at `speed` px/s and
 * slower at the end, as the touch input reports it: 8 to 12 ms apart, and one of five is lost
 */
struct real {
	int32_t in, way, aside, speed;
	/* It rests so long before it lets go */
	uint32_t rest;
	/* It goes on and opens, or back */
	bool opens;
};

static lv_point_t real_at(const struct real *f, uint32_t ms)
{
	int32_t all = f->way * 1000 / f->speed, t = LV_MIN((int32_t)ms, all);
	int32_t gone = f->way * t / all, bend = 24 * t / all * (all - t) / all;

	return (lv_point_t){ 120 + f->aside * t / all + bend, PANEL_H - f->in - gone };
}

/* How long it takes until the center moves, in ms, and until it is under the finger */
static uint32_t rise_ms, under_ms;

/*
 * The edge of the center goes after the finger from its first frame on, nearer with each, and is
 * under it to the px from a while on: as far as it goes, and as long as it rests. What becomes of
 * it as the finger lets go is up to the finger, wherever the center has got to
 */
static void check_real(const struct real *f)
{
	static const uint32_t apart[] = { 8, 12, 10, 9, 11 };
	uint32_t all = (uint32_t)(f->way * 1000 / f->speed) + f->rest, t0 = osal_time_ms(), due = 0;
	lv_point_t at = real_at(f, 0);
	int32_t behind = PANEL_H, before;
	int failures = test_failures;
	unsigned int n = 0;

	rise_ms = under_ms = 0;
	finger(0, at.x, at.y, true);
	for (uint32_t t = 0; t < all; t = osal_time_ms() - t0) {
		if (t >= due) {
			due += apart[n % 5];
			if (n++ % 5 != 3) {
				at = real_at(f, t);
				finger(0, at.x, at.y, true);
			}
		}
		go(2);
		if (tr_sheet_top() < 0 || (!rise_ms && tr_sheet_top() == PANEL_H))
			continue;
		rise_ms = rise_ms ? rise_ms : osal_time_ms() - t0;
		before = behind;
		behind = tr_sheet_top() - at.y;
		/* The finger has gone on by a report's way meanwhile, two with one lost */
		CHECK(behind >= 0 && behind <= before + f->speed * 24 / 1000 + 1);
		if (!behind && !under_ms)
			under_ms = osal_time_ms() - t0;
		if (osal_time_ms() - t0 > rise_ms + CATCH + FRAME)
			CHECK_EQ(behind, 0);
	}
	at = real_at(f, all);
	finger(0, at.x, at.y, false);
	if (f->opens)
		opened(__LINE__);
	else
		gone("root", __LINE__);
	printf("  from %d at %d px/s, %d up and %d across: moves after %u ms, there after %u\n",
	       (int)f->in, (int)f->speed, (int)f->way, (int)f->aside, (unsigned int)rise_ms,
	       (unsigned int)under_ms);
	if (test_failures != failures)
		printf("  that finger\n");
}

static void real_fingers(void)
{
	static const struct real fingers[] = {
		{ 8, 300, 0, 300, 0, true },
		{ 45, 300, 20, 300, 0, true },
		{ 30, 300, -20, 600, 0, true },
		{ 45, 320, 10, 1000, 0, true },
		{ 60, 320, -10, 1500, 0, true },
		/* At a shallow angle: nearly twice as far across as up, and more than that */
		{ 45, 150, 260, 600, 0, true },
		{ 60, 60, 230, 200, 0, false },
		/* It rests on the way, a third of the way up by where it is, and below that */
		{ 50, 150, 0, 900, 400, true },
		{ 50, 80, 0, 900, 400, false },
		{ 110, 300, 0, 800, 0, true },
	};

	for (size_t i = 0; i < DC_ARRAY_SIZE(fingers); i++) {
		go(1500);
		check_real(&fingers[i]);
		if (!fingers[i].opens)
			continue;
		check_ground(__LINE__);
		CHECK(side());
		gone("root", __LINE__);
	}
	/* One that is off the glass before anything was ready has thrown it up all the same */
	go(1500);
	finger(0, 200, PANEL_H - 50, true);
	for (int i = 1; i <= 3; i++)
		finger(1, 200, PANEL_H - 50 - 40 * i, true);
	finger(1, 200, PANEL_H - 170, false);
	opened(__LINE__);
	CHECK(side());
	gone("root", __LINE__);

	/* It is the finger's wherever that goes: over the upper edge, and back down again */
	go(1500);
	finger(0, 200, PANEL_H - 50, true);
	for (int32_t y = PANEL_H - 60; y > 0; y -= 20) {
		finger(0, 200, y, true);
		go(12);
	}
	go(CATCH);
	finger(0, 200, 0, true);
	CHECK_EQ(tr_sheet_top(), 0);
	for (int32_t y = 10; y < PANEL_H - 60; y += 30) {
		finger(0, 200, y, true);
		go(12);
		CHECK_EQ(tr_sheet_top(), y);
	}
	go(200);
	/* Most of the way down again, where it stays if let go */
	finger(0, 200, PANEL_H - 100, true);
	go(200);
	CHECK_EQ(tr_sheet_top(), PANEL_H - 100);
	finger(0, 200, PANEL_H - 100, false);
	gone("root", __LINE__);
	/* At the very top there is nothing left to move: it is open as the finger lets go */
	go(1500);
	finger(0, 200, PANEL_H - 50, true);
	for (int32_t y = PANEL_H - 60; y > 0; y -= 20) {
		finger(0, 200, y, true);
		go(12);
	}
	finger(0, 200, 0, true);
	go(200);
	finger(0, 200, 0, false);
	go(60);
	CHECK(control_shown());
	opened(__LINE__);
	/* Pulled down it goes by as much as the finger, from wherever that is, as ever */
	finger(0, 200, 150, true);
	for (int i = 1; i <= 10; i++) {
		finger(0, 200, 150 + 20 * i, true);
		CHECK_EQ(tr_sheet_top(), 20 * i);
		go(12);
	}
	finger(0, 200, 350, false);
	gone("root", __LINE__);
}

static unsigned int s_hit;

static void on_hit(lv_event_t *e)
{
	(void)e;
	s_hit++;
}

/* The center follows a finger that goes up from the lowest px of the watch face, from the first
 * move on, and goes on or back as that lets go. Nowhere else, and for nothing else there */
static void from_below(void)
{
	static const int32_t moved_by[SHOTS] = { 4, 12, 60, 150, 300, 440, 200, 260 };
	static uint16_t shots[SHOTS][COLUMNS][PANEL_H], center[COLUMNS][PANEL_H];
	static const int32_t rows[] = { 250, PANEL_H - 6, PANEL_H - 60 };
	struct osal_heap_stats heap;
	lv_obj_t *button;
	size_t used, along[3];
	lv_area_t at;
	int32_t behind = 6;

	go(2000);
	/* Made ready as the finger is there, unseen */
	finger(0, 205, PANEL_H - 6, true);
	go(300);
	on_top("root", __LINE__);
	CHECK(lv_screen_active() == layer_screen() && !tr_busy());
	for (int i = 0; i < SHOTS; i++) {
		finger(0, 205, PANEL_H - 6 - moved_by[i], true);
		on_top("control", __LINE__);
		CHECK(tr_busy() && !control_shown());
		columns(shots[i]);
		go(16);
	}
	finger(0, 205, PANEL_H - 6 - 300, true);
	go(20);
	finger(0, 205, PANEL_H - 6 - 330, false);
	CHECK(lv_screen_active() != layer_screen());
	opened(__LINE__);
	columns(center);
	check_ground(__LINE__);
	/* By as much as the finger has moved, at first, and then under it, 6 px above the edge */
	for (int i = 0; i < SHOTS; i++) {
		int32_t now = moved_by[i] + 6 - drawn_up(shots[i], center);

		CHECK(now >= 0 && now <= behind && (i || now == 6));
		behind = now;
	}
	CHECK(behind <= 1);
	CHECK(side());
	gone("root", __LINE__);
	go(2000);
	CHECK_EQ(osal_heap_stats(&heap), 0);
	used = heap.used;

	/* A flick, short and with nothing ready for it, and one that goes far */
	for (int i = 0; i < 3; i++) {
		static const int32_t px[] = { 70, 300, 480 };

		(void)up_from(PANEL_H - 1, px[i], 8);
		opened(__LINE__);
		/* As with the key it is there with its buttons, and closes as ever */
		CHECK(find("light") != NULL);
		if (i)
			swipe(200, 100, 0, 300, 8, 16, false);
		else
			CHECK(crown());
		gone("root", __LINE__);
		go(1200);
	}
	/* Given back: let go of early, and thrown down again */
	CHECK(up_from(PANEL_H - EDGE, 120, 60));
	gone("root", __LINE__);
	swipe(205, PANEL_H - 5, 0, -300, 8, 40, true);
	go(20);
	swipe(205, PANEL_H - 305, 0, 200, 4, 16, false);
	gone("root", __LINE__);
	/* And taken again before it is back, or down from an opened one */
	for (int i = 0; i < 2; i++) {
		if (i) {
			CHECK(crown());
			go(60);
		} else {
			(void)up_from(PANEL_H - 5, 120, 60);
			go(60);
		}
		CHECK(tr_busy());
		(void)up_from(PANEL_H - 5, 300, 20);
		opened(__LINE__);
	}
	CHECK(side());
	gone("root", __LINE__);
	go(2000);
	CHECK_EQ(osal_heap_stats(&heap), 0);
	CHECK(heap.used <= used + 4096);

	/* The keys while the finger has it: the side key has it go on, the crown has it go. The
	 * finger is nobody's then */
	get_to(DRAWN);
	CHECK(side());
	go(300);
	finger(0, 200, PANEL_H - 100, true);
	finger(16, 200, PANEL_H - 5, true);
	finger(16, 200, PANEL_H - 5, false);
	opened(__LINE__);
	CHECK(side());
	gone("root", __LINE__);
	get_to(DRAWN);
	CHECK(crown());
	go(16);
	finger(0, 200, 100, true);
	finger(16, 200, 100, false);
	gone("root", __LINE__);
	/* And before it has moved: the press is the key's as ever, and is as quick */
	get_to(NEAR);
	CHECK(side());
	finger(16, 200, PANEL_H - 5, false);
	opened(__LINE__);
	CHECK(side());
	gone("root", __LINE__);

	/* From farther up it is nobody's; and along the edge the strip's */
	CHECK(!up_from(PANEL_H - BELOW - 1, 300, 16));
	go(600);
	on_top("root", __LINE__);
	for (int i = 0; i < 3; i++) {
		swipe(360, rows[i], -100, 0, 6, 16, true);
		go(400);
		CHECK(tr_busy());
		CHECK_EQ(osal_heap_stats(&heap), 0);
		along[i] = heap.used;
		finger(0, 260, rows[i], false);
		go(900);
		CHECK_EQ(root_index(), 0);
	}
	/* What was made ready of the center does not take the room of what moves instead */
	CHECK(along[1] < along[0] + 64 * 1024 && along[2] < along[0] + 64 * 1024);
	/* Also one that goes up a little on its way across, as a thumb does */
	for (int i = 1; i < 3; i++) {
		swipe(360, rows[i], -300, -130 * (i - 1), 6, 16, false);
		go(900);
		CHECK_EQ(root_index(), 1);
		/* On an application's page it is not there */
		not_there("root", __LINE__);
		CHECK_EQ(root_index(), 1);
		swipe(50, rows[i], 300, -130 * (i - 1), 6, 16, false);
		go(900);
		CHECK_EQ(root_index(), 0);
	}

	/* A tap at the edge is the face's, and so is a finger that stays. The center follows one
	 * that wobbles, which is a tap all the same. Nothing is left of it */
	button = lv_button_create(root_host(0));
	lv_obj_set_size(button, 120, 24);
	lv_obj_add_event_cb(button, on_hit, LV_EVENT_CLICKED, NULL);
	go(2000);
	CHECK_EQ(osal_heap_stats(&heap), 0);
	used = heap.used;
	/* In the middle below, and in the corners above that, where the faces have something */
	for (int i = 0; i < 12; i++) {
		static const uint32_t down[] = { 10, 60, 250, 120 };
		static const lv_align_t place[] = { LV_ALIGN_BOTTOM_MID, LV_ALIGN_BOTTOM_LEFT,
						    LV_ALIGN_BOTTOM_RIGHT };
		int how = i % 4;
		int32_t x;

		lv_obj_align(button, place[i / 4], 0, i / 4 ? -60 : 0);
		lv_obj_update_layout(button);
		lv_obj_get_coords(button, &at);
		x = (at.x1 + at.x2) / 2;
		finger(0, x, at.y1 + 12, true);
		go(down[how]);
		if (how >= 2) {
			finger(0, x, at.y1 + (how == 3 ? 7 : 12), true);
			go(20);
		}
		CHECK_EQ(lv_obj_has_state(button, LV_STATE_PRESSED), how == 2);
		CHECK_EQ(tr_busy(), how == 3);
		finger(0, x, at.y1 + (how == 3 ? 7 : 12), false);
		go(400);
		CHECK_EQ(s_hit, i + 1);
		gone("root", __LINE__);
	}
	go(2000);
	CHECK_EQ(osal_heap_stats(&heap), 0);
	CHECK(heap.used <= used + 4096);
	lv_obj_delete(button);
	/* And one that is held there has the faces to choose from */
	finger(0, 60, PANEL_H - 60, true);
	go(CONFIG_JANUS_GESTURE_HOLD_MS);
	finger(0, 60, PANEL_H - 60, true);
	comes("picker", __LINE__);
	finger(0, 60, PANEL_H - 60, false);
	closes("picker", "root", __LINE__);

	/* What moves on the face holds still for the pictures alone */
	s_turns.obj = lv_obj_create(layer_screen());
	lv_obj_remove_style_all(s_turns.obj);
	lv_obj_set_size(s_turns.obj, 200, 200);
	lv_obj_set_style_bg_opa(s_turns.obj, LV_OPA_COVER, 0);
	CHECK(gui_motion_run(&s_turns.motion, on_frame, NULL));
	turns_on(__LINE__);
	finger(0, 205, PANEL_H - 6, true);
	CHECK(!gui_motion_busy());
	go(300);
	turns_on(__LINE__);
	CHECK(up_from(PANEL_H - 6, 300, 16));
	opened(__LINE__);
	turns_on(__LINE__);
	CHECK(side());
	gone("root", __LINE__);
	turns_on(__LINE__);
	/* A finger that goes at once and is given back before anything was ready */
	finger(0, 205, PANEL_H - 6, true);
	finger(4, 205, PANEL_H - 40, true);
	finger(4, 205, PANEL_H - 40, true);
	CHECK(!gui_motion_busy());
	finger(150, 205, PANEL_H - 40, false);
	go(20);
	turns_on(__LINE__);
	gone("root", __LINE__);
	gui_motion_stop(&s_turns.motion);
	lv_obj_delete(s_turns.obj);
	go(100);

	/* Not over anything else: the menu, an application launched from it, Settings with a page
	 * open, the faces to choose from, an alert, the power menu, the center */
	CHECK(crown());
	go(1500);
	not_there("launcher", __LINE__);
	home();
	CHECK(crown());
	go(1500);
	touch(205 + 88, 247);
	go(1500);
	not_there("launched", __LINE__);
	CHECK(crown());
	go(1200);
	home();
	CHECK_EQ(picker_open(), 0);
	go(1500);
	not_there("picker", __LINE__);
	closes("picker", "root", __LINE__);
	publish_sat();
	comes("alert", __LINE__);
	not_there("alert", __LINE__);
	closes("alert", "root", __LINE__);
	CHECK_EQ(wm_power_open(), 0);
	comes("power", __LINE__);
	not_there("power", __LINE__);
	CHECK(crown());
	go(900);
	on_top("root", __LINE__);
	open_center();
	(void)up_from(PANEL_H - 8, 200, 16);
	go(1200);
	opened(__LINE__);
	CHECK(side());
	gone("root", __LINE__);
	/* From the top there is nothing for a finger on the face, as before */
	swipe(205, 5, 0, 300, 8, 16, false);
	go(600);
	on_top("root", __LINE__);
	CHECK_EQ(root_index(), 0);
}

/* An application from its icon in the menu, or over what is open */
static void launch(const char *name)
{
	int rc = 0;

	for (int i = 0; i < 300 && !(rc = nav_menu_launch(name)); i++)
		go(5);
	CHECK_EQ(rc, 1);
	go(600);
	on_top("launched", __LINE__);
}

/* What is under the center is where it was, and the same, whichever way that goes: the part of
 * its page with that name, which has been moved */
static void comes_back(const char *name, unsigned int line)
{
	lv_obj_t *obj = lv_obj_find_by_name(layer_screen(), name);
	const char *on = top();
	size_t depth = pm_depth();
	int32_t y = obj ? lv_obj_get_scroll_y(obj) : 0;
	int before = test_failures;
	lv_area_t at, is;

	CHECK(obj != NULL);
	if (!obj)
		return;
	lv_obj_get_coords(obj, &at);
	for (int way = 0; way < 3; way++) {
		open_center();
		if (way == 0)
			CHECK(side());
		else if (way == 1)
			CHECK(crown());
		else
			swipe(200, 100, 0, 300, 8, 16, false);
		gone(on, line);
		go(300);
		CHECK_EQ(pm_depth(), depth);
		CHECK(lv_obj_find_by_name(layer_screen(), name) == obj);
		lv_obj_get_coords(obj, &is);
		CHECK(at.x1 == is.x1 && at.y1 == is.y1 && lv_obj_is_visible(obj));
		CHECK_EQ(lv_obj_get_scroll_y(obj), y);
	}
	if (test_failures != before)
		printf("  back to %s, line %u\n", name, line);
}

static int32_t count(void)
{
	/* Struct hello_main (tests/apps/hello/hello.h), which begins at 0 with the application */
	int32_t taps = -1;

	CHECK_EQ(dc_read(dc_topic_find("hello0/main"), &taps, sizeof(taps)), DC_OK);
	return taps;
}

/* The crown, the side key and a pull lead back to where the user was: into a page over two others,
 * scrolled; to the second page of the steps; and to an application that has counted */
static void ways_back(void)
{
	lv_obj_t *list;

	launch("preferences");
	/* To the end of the root's list, where General is */
	CHECK(turn(4));
	go(1200);
	touch_in("general");
	go(900);
	touch_in("about");
	go(900);
	CHECK_EQ(pm_depth(), 2);
	/* The pages under it have a list of that name too: this one by a line of its own */
	list = lv_obj_find_by_name(layer_screen(), "unmeasured");
	for (int i = 0; list && i < 3; i++)
		list = lv_obj_get_parent(list);
	CHECK(turn(2));
	go(900);
	CHECK(list && lv_obj_get_scroll_y(list) > 40);
	comes_back("unmeasured", __LINE__);
	CHECK(crown());
	go(1200);
	on_top("launcher", __LINE__);

	launch("steps");
	/* 56 px a detent */
	CHECK(turn(4));
	go(1200);
	list = lv_obj_find_by_name(layer_screen(), "pages");
	CHECK(list && lv_obj_get_scroll_y(list) > 200);
	comes_back("pages", __LINE__);
	CHECK(crown());
	go(1200);

	launch("hello0");
	CHECK_EQ(count(), 0);
	touch_in("tap");
	touch_in("tap");
	go(100);
	CHECK_EQ(count(), 2);
	comes_back("tap", __LINE__);
	CHECK_EQ(count(), 2);
	/* And goes on: it is the application's again */
	touch_in("tap");
	go(100);
	CHECK_EQ(count(), 3);
	CHECK(crown());
	go(1200);
	home();
}

/* ---------------------------------------------------------------- the buttons */

enum look {
	OFF,
	LATER,
	ON,
	DIM,
};

/* How a button looks: filled, light gray, translucent, or that with a faint icon */
static void looks(const char *name, enum look want, unsigned int line)
{
	lv_obj_t *b = find(name);
	lv_opa_t opa;
	enum look is;

	if (!b)
		return;
	opa = lv_obj_get_style_bg_opa(b, 0);
	is = opa == LV_OPA_COVER			 ? ON :
	     opa > LV_OPA_50				 ? LATER :
	     lv_obj_get_style_text_opa(b, 0) < LV_OPA_50 ? DIM :
							   OFF;
	if (is != want) {
		printf("  FAIL %s:%u: %s looks %d, not %d\n", __FILE__, line, name, is, want);
		test_failures++;
	}
}

/* The text of a label in sight, or none */
static void says(const char *name, const char *text, unsigned int line)
{
	lv_obj_t *label = find(name);
	const char *is;

	if (!label)
		return;
	is = lv_obj_is_visible(label) ? lv_label_get_text(label) : NULL;
	if (text ? !is || strcmp(is, text) : is != NULL) {
		printf("  FAIL %s:%u: %s says %s, not %s\n", __FILE__, line, name, is ? is : "none",
		       text ? text : "none");
		test_failures++;
	}
}

static void reply(int status)
{
	CHECK(s_svc.call != NULL);
	if (s_svc.call)
		dc_reply(s_svc.call, status, NULL);
	s_svc.call = NULL;
	go(10);
}

/* The switch turns under the finger, before the service has said anything; what it says then is
 * what the button shows */
static void switches(const char *name, unsigned int *asked, void (*publish)(bool on),
		     const char *refused)
{
	unsigned int n = *asked;

	publish(false);
	go(10);
	looks(name, OFF, __LINE__);
	/* Good */
	s_svc.waits = true;
	touch_on(name);
	CHECK_EQ(*asked, n + 1);
	looks(name, ON, __LINE__);
	publish(true);
	reply(DC_OK);
	looks(name, ON, __LINE__);
	noticed(NULL, __LINE__);
	/* Bad: back, with a notice */
	touch_on(name);
	looks(name, OFF, __LINE__);
	reply(DC_EBUSY);
	looks(name, ON, __LINE__);
	noticed(refused, __LINE__);
	/* None: back after two seconds */
	touch_on(name);
	looks(name, OFF, __LINE__);
	CHECK_EQ(*asked, n + 3);
	go(1500);
	looks(name, OFF, __LINE__);
	go(700);
	looks(name, ON, __LINE__);
	noticed("Couldn't change that", __LINE__);
	/* An answer that comes later than that is nobody's */
	reply(DC_OK);
	looks(name, ON, __LINE__);
	/* Two taps in a row: the second is asked for once the first is answered */
	touch_on(name);
	touch_on(name);
	looks(name, ON, __LINE__);
	CHECK_EQ(*asked, n + 4);
	publish(false);
	reply(DC_OK);
	CHECK_EQ(*asked, n + 5);
	looks(name, ON, __LINE__);
	publish(true);
	reply(DC_OK);
	looks(name, ON, __LINE__);
	/* And what somebody else has changed shows by itself */
	publish(false);
	go(10);
	looks(name, OFF, __LINE__);
	noticed(NULL, __LINE__);
	CHECK_EQ(*asked, n + 5);
	s_svc.waits = false;
}

static void saver_is(bool on)
{
	publish_saver(on, true);
}

static void phone(void)
{
	static const struct {
		enum dc_phone_feature ring;
		const char *why;
	} cannot[] = {
		{ DC_FEATURE_UNKNOWN, "Phone not connected" },
		{ DC_FEATURE_UNPAIRED, "Phone not connected" },
		{ DC_FEATURE_AWAY, "Phone not connected" },
		{ DC_FEATURE_MISSING, "Update the Janus app" },
		{ DC_FEATURE_NEVER, "This phone can't ring" },
	};

	/* By what the phone at hand can do, and a tap says why it cannot */
	for (size_t i = 0; i < DC_ARRAY_SIZE(cannot); i++) {
		publish_ring(cannot[i].ring);
		go(10);
		looks("find", DIM, __LINE__);
		touch_on("find");
		noticed(cannot[i].why, __LINE__);
	}
	CHECK_EQ(s_svc.find, 0);
	publish_ring(DC_FEATURE_READY);
	go(10);
	looks("find", OFF, __LINE__);
	/* It rings for ten seconds, and the button says so */
	touch_on("find");
	looks("find", ON, __LINE__);
	CHECK(s_svc.find == 1 && s_svc.seconds == 10);
	go(9000);
	looks("find", ON, __LINE__);
	go(1500);
	looks("find", OFF, __LINE__);
	/* A tap ends it, also after the center has been closed meanwhile */
	touch_on("find");
	CHECK_EQ(s_svc.find, 2);
	CHECK(side());
	gone("root", __LINE__);
	open_center();
	looks("find", ON, __LINE__);
	touch_on("find");
	CHECK(s_svc.find == 3 && s_svc.seconds == 0);
	looks("find", OFF, __LINE__);
	/* The phone goes while it rings, and one that does not ring */
	touch_on("find");
	looks("find", ON, __LINE__);
	publish_ring(DC_FEATURE_AWAY);
	go(10);
	looks("find", DIM, __LINE__);
	publish_ring(DC_FEATURE_READY);
	go(10);
	looks("find", OFF, __LINE__);
	s_svc.status = DC_ETIMEOUT;
	touch_on("find");
	go(10);
	looks("find", OFF, __LINE__);
	noticed("Couldn't reach your phone", __LINE__);
	s_svc.status = DC_OK;
}

static void quiets(void)
{
	/* Off, later, on: with the time, which has the watch's clock format */
	publish_quiet(DC_QUIET_OFF, DC_QUIET_NEVER, 0);
	go(10);
	looks("quiet", OFF, __LINE__);
	says("quiet_when", NULL, __LINE__);
	publish_quiet(DC_QUIET_LATER, DC_QUIET_TODAY, 22 * 60);
	go(10);
	looks("quiet", LATER, __LINE__);
	says("quiet_when", "At 22:00", __LINE__);
	publish_quiet(DC_QUIET_ON, DC_QUIET_TOMORROW, 7 * 60 + 5);
	go(10);
	looks("quiet", ON, __LINE__);
	says("quiet_when", "Until 7:05", __LINE__);
	publish_locale("en", true);
	publish_quiet(DC_QUIET_LATER, DC_QUIET_TODAY, 22 * 60);
	go(10);
	says("quiet_when", "At 10:00 PM", __LINE__);
	publish_locale("en", false);
	go(10);
	says("quiet_when", "At 22:00", __LINE__);
	publish_quiet(DC_QUIET_ON, DC_QUIET_NEVER, 0);
	go(10);
	says("quiet_when", "Always On", __LINE__);

	/* A tap turns it off at once, without a question. Refused, it is on again */
	s_svc.status = DC_EINVAL;
	touch_on("quiet");
	CHECK(s_svc.quiet == 1 && s_svc.choice == DC_QUIET_SET_OFF);
	go(10);
	looks("quiet", ON, __LINE__);
	noticed("Couldn't change that", __LINE__);
	s_svc.status = DC_OK;
	touch_on("quiet");
	go(10);
	looks("quiet", OFF, __LINE__);
	opened(__LINE__);

	/* No answer to what there is to choose from: no page */
	s_svc.choices_rc = DC_ENODATA;
	touch_on("quiet");
	noticed("Couldn't change that", __LINE__);
	opened(__LINE__);
	s_svc.choices_rc = DC_OK;

	/* The ways, with their ends. That which needs a clock is there, and is not to be had */
	s_svc.choices = (struct dc_quiet_choices){
		.count = 3,
		.list = { { DC_QUIET_SET_HOUR, 1, { 0, 11 * 60 + 5, DC_QUIET_TODAY } },
			  { DC_QUIET_SET_MORNING, 0, { 0, 9 * 60, DC_QUIET_NEVER } },
			  { DC_QUIET_SET_ON, 1, { 0, 0, DC_QUIET_NEVER } } },
	};
	touch_on("quiet");
	go(900);
	on_top("control_quiet", __LINE__);
	says("name0", "For 1 Hour", __LINE__);
	says("until0", "Until 11:05 today", __LINE__);
	says("name1", "Until Morning", __LINE__);
	says("until1", "Set the time first", __LINE__);
	says("name2", "Always On", __LINE__);
	says("until2", "Until you turn it off", __LINE__);
	CHECK(lv_obj_get_style_opa(find("way1"), 0) < LV_OPA_COVER);
	CHECK_EQ(lv_obj_get_style_opa(find("way0"), 0), LV_OPA_COVER);
	touch_on("way1");
	go(700);
	on_top("control_quiet", __LINE__);
	CHECK_EQ(s_svc.quiet, 2);
	/* The next minute, the clock set by now, has other ends and one way less */
	s_svc.choices.list[0].end.minute++;
	s_svc.choices.list[1].can = 1;
	s_svc.choices.list[1].end.day = DC_QUIET_TOMORROW;
	s_svc.choices.count = 2;
	publish_time(10, 6);
	go(20);
	says("until0", "Until 11:06 today", __LINE__);
	says("until1", "Until 9:00 tomorrow", __LINE__);
	says("name2", NULL, __LINE__);
	/* One is chosen: on, and back */
	s_svc.waits = true;
	touch_on("way0");
	go(700);
	opened(__LINE__);
	CHECK(s_svc.quiet == 3 && s_svc.choice == DC_QUIET_SET_HOUR);
	looks("quiet", ON, __LINE__);
	says("quiet_when", NULL, __LINE__);
	publish_quiet(DC_QUIET_ON, DC_QUIET_TODAY, 11 * 60 + 6);
	reply(DC_OK);
	says("quiet_when", "Until 11:06", __LINE__);
	/* The services do not know a third at once */
	s_svc.waits = false;
	touch_on("quiet");
	go(10);
	looks("quiet", OFF, __LINE__);
}

static void buttons(void)
{
	unsigned int felt;

	open_center();
	felt = s_felt;
	switches("vibration", &s_svc.haptics, publish_haptics, "Couldn't change that");
	CHECK_EQ(s_svc.vibrate, 1);
	/* On is felt, each time it was turned on */
	CHECK_EQ(s_felt, felt + 2);
	switches("saver", &s_svc.saver, saver_is, "Not while charging");
	/* On the charger there is nothing to save, and a tap says why */
	publish_saver(false, false);
	go(10);
	looks("saver", DIM, __LINE__);
	touch_on("saver");
	noticed("Not while charging", __LINE__);
	CHECK_EQ(s_svc.saver, 5);
	publish_saver(false, true);
	says("level", "86%", __LINE__);
	publish_battery(41, DC_BATTERY_OK);
	go(20);
	says("level", "41%", __LINE__);
	phone();
	quiets();
	CHECK(side());
	gone("root", __LINE__);
}

/* After each frame of a turn to both ends and back the panel has the page as it is */
static void brightness_drawn(void)
{
	if (!panel_start(2))
		return;
	for (int i = 0; i < 220; i++) {
		if (i < 150 && i % 5 == 0)
			CHECK(turn(i < 60 ? 1 : i < 120 ? -2 : 1));
		go(8);
		panel_look(__FILE__, __LINE__);
	}
	panel_stop("the brightness", 60);
	go(1200);
}

/* The bar of the brightness, by the crown and a finger. The number is the setting's, and the bar's
 * once it has been let go */
static void brightness(void)
{
	unsigned int n;

	open_center();
	touch_on("brightness");
	go(900);
	on_top("control_brightness", __LINE__);
	says("percent", "50%", __LINE__);
	CHECK(lv_obj_has_state(find("light"), LV_STATE_CHECKED));
	/* A detent is 5 of a hundred */
	n = s_svc.display;
	CHECK(turn(2));
	go(700);
	CHECK(s_svc.display > n && s_svc.brightness == 60);
	says("percent", "60%", __LINE__);
	/* One value is on its way at a time, and the newest is the last */
	s_svc.waits = true;
	n = s_svc.display;
	swipe(205, 260, 0, 40, 10, 30, false);
	go(200);
	CHECK_EQ(s_svc.display, n + 1);
	reply(DC_OK);
	CHECK_EQ(s_svc.display, n + 2);
	CHECK(s_svc.brightness < 55);
	publish_brightness(s_svc.brightness);
	reply(DC_OK);
	CHECK_EQ(s_svc.display, n + 2);
	/* As far down as it goes: never dark, and the light is seen on what is behind it */
	s_svc.waits = false;
	swipe(205, 160, 0, 300, 10, 30, false);
	go(300);
	CHECK_EQ(s_svc.brightness, 5);
	says("percent", "5%", __LINE__);
	CHECK(!lv_obj_has_state(find("light"), LV_STATE_CHECKED));
	go(1200);
	/* Refused: the number has never said otherwise, and the bar goes back */
	s_svc.status = DC_EBUSY;
	CHECK(turn(8));
	go(400);
	noticed("Couldn't change that", __LINE__);
	says("percent", "5%", __LINE__);
	CHECK(!lv_obj_has_state(find("light"), LV_STATE_CHECKED));
	s_svc.status = DC_OK;
	go(1500);
	/* Somebody else changes it */
	publish_brightness(80);
	go(500);
	says("percent", "80%", __LINE__);
	CHECK(lv_obj_has_state(find("light"), LV_STATE_CHECKED));
	brightness_drawn();
	/* A drag along the bar closes nothing, and the crown goes back to the buttons */
	on_top("control_brightness", __LINE__);
	CHECK(crown());
	go(700);
	opened(__LINE__);
	CHECK(side());
	gone("root", __LINE__);
}

/* Settings opens behind the center, from the face, over another application and over itself, and
 * the crown leads from there to the menu, as from any application */
static void settings(void)
{
	open_center();
	turn(20);
	go(1200);
	touch_on("settings");
	go(1200);
	gone("launched", __LINE__);
	CHECK(lv_obj_find_by_name(layer_screen(), "general") != NULL);
	/* It is there already */
	open_center();
	turn(20);
	go(1200);
	touch_on("settings");
	go(1200);
	gone("launched", __LINE__);
	CHECK(lv_obj_find_by_name(layer_screen(), "general") != NULL);
	CHECK(crown());
	go(1200);
	on_top("launcher", __LINE__);
	/* From the open menu, and the screen goes dark on the way there */
	open_center();
	turn(20);
	go(1200);
	touch_on("settings");
	publish_screen(DC_SCREEN_OFF);
	go(30);
	CHECK(lv_screen_active() == layer_screen() && !tr_busy());
	publish_screen(DC_SCREEN_ON);
	go(1500);
	gone(top(), __LINE__);
	if (!strcmp(top(), "launched")) {
		CHECK(crown());
		go(1200);
	}
	on_top("launcher", __LINE__);
	home();
}

/* How Settings' page comes: held back until then, and then, or never, or as one that fails */
static struct {
	uint32_t until;
	bool fails;
	unsigned int asked;
} s_page;

static int page_step(const char *path)
{
	if (strcmp(path, "S:system/preferences/root.xml"))
		return 1;
	s_page.asked++;
	if (s_page.fails)
		return -1;
	return (int32_t)(osal_time_ms() - s_page.until) >= 0;
}

/* A tap on Settings, whose page takes ms to come, or fails */
static void ask_settings(uint32_t ms, bool fails)
{
	open_center();
	lv_obj_scroll_to_y(find("list"), 500, LV_ANIM_OFF);
	go(20);
	s_page.until = osal_time_ms() + ms;
	s_page.fails = fails;
	s_page.asked = 0;
	page_step_hook = page_step;
	touch_on("settings");
}

static lv_opa_t gear(void)
{
	lv_obj_t *b = find("settings");

	return b ? lv_obj_get_style_text_opa(lv_obj_get_child(b, -1), 0) : 0;
}

/* The center waits for ms, at rest and in front, with the button lit and its icon breathing */
static void works(uint32_t ms, unsigned int line)
{
	int before = test_failures, lo = 255, hi = 0;

	for (uint32_t t = 0; t < ms; t += 50) {
		lv_opa_t opa = gear();

		on_top("control", line);
		CHECK(lv_screen_active() != layer_screen() && !tr_busy());
		looks("settings", ON, line);
		lo = LV_MIN(lo, opa);
		hi = LV_MAX(hi, opa);
		go(50);
		if (test_failures != before)
			return;
	}
	/* A breath takes 1.2 s */
	CHECK(ms < 1200 ? lo < hi : lo < 100 && hi > 240);
}

/* What the center lies over: it is the same after a tap that has come to nothing */
struct under {
	const char *top;
	bool menu;
	lv_obj_t *obj;
	int32_t y;
};

/* The center is at rest, as if nobody had tapped, and goes away over what was there before it */
static void nothing_came(const struct under *was, unsigned int line)
{
	int before = test_failures;

	looks("settings", OFF, line);
	CHECK_EQ(gear(), LV_OPA_COVER);
	CHECK(side());
	gone(was->top, line);
	CHECK_EQ(nav_menu_entered(), was->menu);
	CHECK(lv_obj_find_by_name(layer_screen(), "general") == NULL);
	CHECK(lv_obj_find_by_name(layer_screen(), "pages") == was->obj);
	CHECK(!was->obj || lv_obj_get_scroll_y(was->obj) == was->y);
	if (test_failures != before)
		printf("  over %s, line %u\n", was->top, line);
}

/* Over what is there now; all of it, or what goes on under the center alone */
static void waits_over(const char *name, bool all)
{
	struct under was = { .top = name, .menu = nav_menu_entered() };

	was.obj = lv_obj_find_by_name(layer_screen(), "pages");
	was.y = was.obj ? lv_obj_get_scroll_y(was.obj) : 0;
	on_top(name, __LINE__);

	/* One that cannot be built is told of at once */
	ask_settings(0, true);
	go(300);
	noticed("Couldn't change that", __LINE__);
	opened(__LINE__);
	nothing_came(&was, __LINE__);
	/* And one that never comes after 3 s */
	if (all) {
		ask_settings(60000, false);
		works(2700, __LINE__);
		CHECK(s_page.asked > 20);
		go(500);
		noticed("Couldn't change that", __LINE__);
		opened(__LINE__);
		/* Nobody goes on with it */
		s_page.asked = 0;
		go(300);
		CHECK_EQ(s_page.asked, 0);
		nothing_came(&was, __LINE__);
	}

	/* Each way out ends the wait: the page may come, but it does not open */
	for (int way = 0; way < (all ? 4 : 1); way++) {
		ask_settings(900, false);
		works(300, __LINE__);
		if (way == 0) {
			CHECK(side());
		} else if (way == 1) {
			CHECK(crown());
		} else if (way == 2) {
			lv_obj_scroll_to_y(find("list"), 0, LV_ANIM_OFF);
			swipe(200, 100, 0, 300, 8, 16, false);
		} else {
			publish_screen(DC_SCREEN_OFF);
			go(30);
			publish_screen(DC_SCREEN_ON);
		}
		go(1500);
		gone(name, __LINE__);
		CHECK_EQ(nav_menu_entered(), was.menu);
		CHECK(lv_obj_find_by_name(layer_screen(), "general") == NULL);
		CHECK(lv_obj_find_by_name(layer_screen(), "pages") == was.obj);
	}

	if (all) {
		/* A question that comes meanwhile goes first, and the center stays below it */
		ask_settings(900, false);
		works(300, __LINE__);
		publish_pairing(DC_PAIRING_ASKING);
		comes("phone", __LINE__);
		go(900);
		on_top("phone", __LINE__);
		CHECK(crown());
		publish_pairing(DC_PAIRING_IDLE);
		go(300);
		opened(__LINE__);
		nothing_came(&was, __LINE__);
	}

	/* A slow one opens, and nothing else does before it */
	ask_settings(1600, false);
	works(1200, __LINE__);
	CHECK_EQ(nav_menu_entered(), was.menu);
	gone("launched", __LINE__);
	CHECK(lv_obj_find_by_name(layer_screen(), "general") != NULL);
	page_step_hook = NULL;
	CHECK(crown());
	go(1200);
	on_top("launcher", __LINE__);
}

/* Settings' page may take long, or not come at all: the center stays for it, over the face and over
 * another application, and either ends in Settings or in what was there */
static void waits(void)
{
	home();
	on_top("root", __LINE__);
	waits_over("root", true);
	launch("steps");
	CHECK(turn(1));
	go(1200);
	waits_over("launched", false);
	home();
}

/* A launch behind the center that is given up, or comes to nothing once it has begun: what was
 * there comes back */
static void undone(void)
{
	lv_obj_t *steps;

	page_step_hook = page_step;
	s_page.fails = false;
	s_page.until = osal_time_ms() + 60000;
	CHECK_EQ(nav_menu_launch("preferences"), 0);
	go(100);
	CHECK_EQ(nav_menu_launch("preferences"), 0);
	CHECK(nav_menu_entered());
	CHECK_EQ(nav_menu_launch(NULL), -1);
	on_top("root", __LINE__);
	CHECK(!nav_menu_entered());
	CHECK_EQ(nav_menu_launch(NULL), 0);
	s_page.fails = true;
	CHECK_EQ(nav_menu_launch("preferences"), 0);
	go(100);
	CHECK_EQ(nav_menu_launch("preferences"), -1);
	on_top("root", __LINE__);
	CHECK(!nav_menu_entered());

	launch("steps");
	CHECK_EQ(nav_menu_launch("preferences"), 0);
	go(100);
	CHECK_EQ(nav_menu_launch("preferences"), -1);
	go(1000);
	on_top("launched", __LINE__);
	steps = lv_obj_find_by_name(layer_screen(), "pages");
	CHECK(steps && lv_obj_is_visible(steps));
	page_step_hook = NULL;
	/* From the menu's own icons a launch is seen again */
	CHECK(crown());
	go(1200);
	on_top("launcher", __LINE__);
	home();
	CHECK_EQ(nav_ahead("nobody"), -1);
}

/* Another language, with the center closed and open: the pages speak it the next time */
static void language(void)
{
	publish_locale("zh", false);
	go(3000);
	publish_quiet(DC_QUIET_LATER, DC_QUIET_TODAY, 22 * 60);
	open_center();
	says("quiet_when", "22:00 \xe5\xbc\x80\xe5\xa7\x8b", __LINE__);
	touch_on("brightness");
	go(900);
	says("title", "\xe4\xba\xae\xe5\xba\xa6", __LINE__);
	publish_locale("en", false);
	go(100);
	says("title", "Brightness", __LINE__);
	CHECK(crown());
	go(700);
	opened(__LINE__);
	CHECK(side());
	gone("root", __LINE__);
	go(3000);
	open_center();
	touch_on("brightness");
	go(900);
	says("title", "Brightness", __LINE__);
	CHECK(side());
	gone("root", __LINE__);
}

/* No room to stage a page over the buttons anew, as the language has changed: it does not open.
 * It does when it is asked for again and there is room. The same for the center itself is in
 * tests/scripts/staging_full.bridge */
static void no_room(void)
{
	open_center();
	publish_locale("zh", false);
	go(100);
	CHECK(gui_preload_hold(0));
	touch_on("brightness");
	go(900);
	opened(__LINE__);
	CHECK(gui_preload_hold(SIZE_MAX));
	touch_on("brightness");
	go(900);
	on_top("control_brightness", __LINE__);
	says("title", "\xe4\xba\xae\xe5\xba\xa6", __LINE__);
	CHECK(side());
	gone("root", __LINE__);
	/* The center itself, for a finger from below: it stays away, and comes for the next one */
	CHECK(gui_preload_hold(0));
	publish_locale("en", false);
	go(1000);
	/* Nor in what the old pages have left */
	CHECK(gui_preload_hold(0));
	test_log_watch("no page control");
	CHECK(!up_from(PANEL_H - 5, 300, 60));
	go(900);
	on_top("root", __LINE__);
	CHECK(test_log_hits >= 1 && test_log_hits <= 2);
	test_log_watch(NULL);
	CHECK(!gui_motion_busy());
	CHECK(gui_preload_hold(SIZE_MAX));
	go(1000);
	(void)up_from(PANEL_H - 5, 300, 16);
	opened(__LINE__);
	CHECK(side());
	gone("root", __LINE__);
	go(3000);
}

void test_control(void)
{
	lv_display_t *disp = lv_display_get_default();

	lv_display_set_resolution(disp, PANEL_W, PANEL_H);
	s_ex = dc_exec_create(kick, NULL);
	CHECK(s_ex != NULL);
	CHECK_EQ(dc_command_handle(&dc_quiet_set, s_ex, on_quiet, NULL), DC_OK);
	CHECK_EQ(dc_command_handle(&dc_settings_haptics_set, s_ex, on_haptics, NULL), DC_OK);
	CHECK_EQ(dc_command_handle(&dc_haptics_play, s_ex, on_play, NULL), DC_OK);
	CHECK_EQ(dc_query_provide(&dc_quiet_choices, give_choices, NULL), DC_OK);
	s_svc.choices = (struct dc_quiet_choices){
		.count = 1, .list = { { DC_QUIET_SET_ON, 1, { 0, 0, DC_QUIET_NEVER } } }
	};
	CHECK_EQ(dc_command_handle(&dc_power_saver_set, s_ex, on_saver, NULL), DC_OK);
	CHECK_EQ(dc_command_handle(&dc_phone_find, s_ex, on_find, NULL), DC_OK);
	CHECK_EQ(dc_command_handle(&dc_settings_display_set, s_ex, on_display, NULL), DC_OK);
	CHECK_EQ(dc_command_handle(&dc_phone_pair_reply, s_ex, on_pair_reply, NULL), DC_OK);
	CHECK_EQ(dc_command_handle(&dc_phone_locate_stop, s_ex, on_locate_stop, NULL), DC_OK);
	publish_locale("en", false);
	publish_screen(DC_SCREEN_ON);
	publish_time(10, 5);
	publish_battery(86, DC_BATTERY_OK);
	publish_brightness(50);
	publish_haptics(true);
	publish_saver(false, true);
	publish_ring(DC_FEATURE_UNPAIRED);
	for (int i = 0, rc = WM_STARTING; i < 1000 && rc == WM_STARTING; i++) {
		osal_sleep_ms(5);
		gui_step();
		rc = wm_start(s_strip, DC_ARRAY_SIZE(s_strip));
		CHECK(rc == WM_STARTING || rc == WM_STARTED);
	}
	/* The first press may come before anything is built, and is not lost */
	go(50);
	CHECK(side());
	opened(__LINE__);
	CHECK(side());
	gone("root", __LINE__);
	go(4000);

	/* Two builds share the work (testcase.yaml), about half of the time each: how the center
	 * comes, and what it does and how it goes */
	if (TEST_CONTROL == 1) {
		/* With as much of LVGL's memory left as on a watch that has just started */
		test_picker();
		keys();
		questions();
		asked();
		asked_early();
		readies();
		stands_still();
		little_memory();
		return;
	}
	ways_out();
	from_below();
	real_fingers();
	ways_back();
	buttons();
	brightness();
	settings();
	waits();
	undone();
	language();
	no_room();
}
