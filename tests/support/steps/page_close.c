// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The watch test of closing a page and of the system notice, docs/architecture/system-surfaces.md,
 * "Watch test", for the development RAM image of the HK10 Pro Max+ only
 * (-DJANUS_TEST_RAM_STEPS=page_close), as steps of the watch step runner (watch_steps.h), on
 * hello3's pages. Its second page closes by its back button (close="true") and by an edge swipe,
 * from the top, from where it was turned to, and from the state it kept under the pickers page.
 * Then the table shows the notice on the gui thread as window management does
 * (wm/overlay/notice.h): on the top layer, on the screen, in the image's language; a second one
 * replaces it; a tap on it reaches the button under it; it goes by itself NOTICE_MS after it was
 * last shown. A last notice, shown shortly before the screen timeout, goes with the panel as it
 * turns off by itself, and a crown press lights the panel again on the same page without it.
 */
#include "../watch_steps.h"

/* Window management's own header, outside every layer's include path: a step table tests the
 * notice, as the simulator's notice command does (tests/scripts/wm_notice_callers.cmake) */
#include "../../../wm/overlay/notice.h"
#include "datacenter/datacenter.h"
#include "datacenter/topics/power.h"
#include "datacenter/topics/system.h"
#include "gui/text.h"
#include "lvgl.h"
#include "wm/display.h"
#include <zephyr/sys/printk.h>
#include <zephyr/sys/util.h>
#include <errno.h>
#include <string.h>

#ifndef CONFIG_JANUS_TEST_APPS
#error "This watch test goes to the tests' applications: add -DCONFIG_JANUS_TEST_APPS=y"
#endif

/* How late the notice may go after NOTICE_MS, by the GUI's timers */
#define NOTICE_SLACK_MS 100
/* How long the runner holds a tap down (watch_steps.h, WS_TAP) */
#define TAP_HELD_MS 60
/* How long before the screen timeout the last notice is shown: the panel turns off well within
 * the notice's NOTICE_MS */
#define LEAD_MS 500
BUILD_ASSERT(LEAD_MS < NOTICE_MS, "the notice is still up as the panel turns off");
/* The longest the panel may take to turn off by itself: the configured screen timeout, which the
 * volatile user volume's settings keep, and a settle's time more */
#define DARK_MS (CONFIG_JANUS_SCREEN_IDLE_MS + 3000)

/* What the steps saw of the notice */
static struct {
	lv_obj_t *view; /* the notice followed, until it goes */
	lv_obj_t *first; /* the one the first step showed */
	const char *key; /* the language key of the text last shown */
	uint32_t shown; /* lv_tick_get() just before that text was shown */
	uint32_t tapped; /* as the tap on it went down */
	uint32_t gone; /* as the notice followed went */
	int gone_screen; /* the panel's state then, DC_SCREEN_* */
	unsigned gone_count; /* the notices followed that went */
	bool asked; /* the last notice was asked for */
	lv_area_t area; /* where the notice was as it was tapped */
} s_seen;

static int screen_state(void)
{
	struct dc_system_screen screen;

	if (dc_read(&dc_system_screen, &screen, sizeof(screen)) != DC_OK) {
		return -1;
	}
	return screen.state;
}

static const char *screen_name(int state)
{
	return state == DC_SCREEN_ON ? "on" : state == DC_SCREEN_OFF ? "off" : "neither";
}

/* The notice on the top layer, the child there named by its page's id
 * (assets/system/notice.xml), and how many such children there are */
static lv_obj_t *notice_view(unsigned *count)
{
	lv_obj_t *top = lv_layer_top(), *view = NULL, *child;
	uint32_t i, n = lv_obj_get_child_count(top);
	const char *name;

	*count = 0;
	for (i = 0; i < n; i++) {
		child = lv_obj_get_child(top, (int32_t)i);
		name = lv_obj_get_name(child);
		if (name && !strcmp(name, "notice")) {
			view = child;
			(*count)++;
		}
	}
	return view;
}

static void notice_deleted(lv_event_t *e)
{
	ARG_UNUSED(e);
	s_seen.view = NULL;
	s_seen.gone = lv_tick_get();
	s_seen.gone_screen = screen_state();
	s_seen.gone_count++;
}

/* The one notice on the top layer, or NULL; the first time the steps see one, they note when it
 * goes and the panel's state then */
static lv_obj_t *follow(void)
{
	unsigned count;
	lv_obj_t *view = notice_view(&count);

	if (count != 1) {
		return NULL;
	}
	if (view != s_seen.view) {
		s_seen.view = view;
		s_seen.gone = 0;
		lv_obj_add_event_cb(view, notice_deleted, LV_EVENT_DELETE, NULL);
	}
	return view;
}

static bool notice_up(void)
{
	return follow() != NULL;
}

static bool notice_gone(void)
{
	unsigned count;

	(void)notice_view(&count);
	return count == 0;
}

/* Show "@key" as window management does; the key and the time for the checks, taken before the
 * notice's own, so that no notice seems to go before its time */
static int show(const char *text)
{
	uint32_t now = lv_tick_get();

	if (notice_show(text) != 0) {
		return -1;
	}
	s_seen.key = text + 1;
	s_seen.shown = now;
	return 0;
}

static int show_settings(void)
{
	return show("@settings.title");
}

static int show_cancel(void)
{
	return show("@battery.cancel");
}

/* The panel's screen timeout in ms as the port takes it (ports/port_default.c): the power
 * profile's, or the configured one where the profile has none */
static uint32_t screen_timeout(void)
{
	struct dc_power_profile profile;

	if (dc_read(&dc_power_profile, &profile, sizeof(profile)) == DC_OK && profile.timeout_s) {
		return profile.timeout_s * 1000U;
	}
	return CONFIG_JANUS_SCREEN_IDLE_MS;
}

/* The settings title once the panel has LEAD_MS left of its screen timeout, then until it is up;
 * refused for a timeout the window does not wait for, or a panel that turned off first */
static int show_before_dark(void)
{
	uint32_t timeout = screen_timeout();
	uint32_t idle = wm_display_idle();

	if (!s_seen.asked) {
		if (!timeout || timeout >= DARK_MS) {
			return -ERANGE;
		}
		if (idle + LEAD_MS < timeout) {
			return 1;
		}
		if (show("@settings.title") != 0) {
			return -1;
		}
		s_seen.asked = true;
	}
	if (notice_up()) {
		return 0;
	}
	return screen_state() == DC_SCREEN_ON ? 1 : -ENODEV;
}

/* The notice whole on the screen, with the translation of the key last shown */
static bool shown_whole(lv_obj_t *view, char *note, size_t size)
{
	lv_obj_t *label = view ? lv_obj_find_by_name(view, "text") : NULL;
	const char *want = s_seen.key ? gui_tr(s_seen.key) : NULL, *text = NULL;
	lv_display_t *disp = lv_display_get_default();
	lv_area_t a;

	if (!view) {
		snprintk(note, size, "no notice");
		return false;
	}
	if (label && lv_obj_check_type(label, &lv_label_class)) {
		text = lv_label_get_text(label);
	}
	lv_obj_get_coords(view, &a);
	snprintk(note, size, "notice %d,%d..%d,%d \"%s\"", (int)a.x1, (int)a.y1, (int)a.x2,
		 (int)a.y2, text ? text : "-");
	return lv_obj_is_visible(view) && text && lv_obj_is_visible(label) && a.x1 >= 0 &&
	       a.y1 >= 0 && a.x2 < lv_display_get_horizontal_resolution(disp) &&
	       a.y2 < lv_display_get_vertical_resolution(disp) && want &&
	       strcmp(want, s_seen.key) && !strcmp(text, want);
}

static bool first_notice(char *note, size_t size)
{
	s_seen.first = follow();
	return shown_whole(s_seen.first, note, size);
}

/* The second notice replaced the first: the same one, which has not gone, with the new text */
static bool replaced(char *note, size_t size)
{
	lv_obj_t *view = follow();

	return shown_whole(view, note, size) && view == s_seen.first && !s_seen.gone_count;
}

/* The middle of the notice, where a finger taps it, over the button under it */
static bool notice_middle(int *x, int *y)
{
	lv_obj_t *view = follow();

	if (!view) {
		return false;
	}
	lv_obj_get_coords(view, &s_seen.area);
	*x = (s_seen.area.x1 + s_seen.area.x2) / 2;
	*y = (s_seen.area.y1 + s_seen.area.y2) / 2;
	s_seen.tapped = lv_tick_get();
	return true;
}

static bool tapped(char *note, size_t size)
{
	snprintk(note, size, "tapped notice %d,%d..%d,%d", (int)s_seen.area.x1, (int)s_seen.area.y1,
		 (int)s_seen.area.x2, (int)s_seen.area.y2);
	return s_seen.tapped != 0;
}

/* The notice went NOTICE_MS after it was last shown, the panel on, after the tap on it */
static bool gone_by_itself(char *note, size_t size)
{
	uint32_t after = s_seen.gone - s_seen.shown;

	snprintk(note, size, "notice gone after %u ms, panel %s", after,
		 screen_name(s_seen.gone_screen));
	return notice_gone() && s_seen.gone_count == 1 && s_seen.gone_screen == DC_SCREEN_ON &&
	       after >= NOTICE_MS && after <= NOTICE_MS + NOTICE_SLACK_MS &&
	       s_seen.gone - s_seen.tapped >= TAP_HELD_MS;
}

/* The last notice went with the panel, before its own time */
static bool gone_with_panel(char *note, size_t size)
{
	uint32_t after = s_seen.gone - s_seen.shown;

	snprintk(note, size, "notice gone after %u ms, panel %s", after,
		 screen_name(s_seen.gone_screen));
	return notice_gone() && s_seen.gone_count == 2 && s_seen.gone_screen == DC_SCREEN_OFF &&
	       after < NOTICE_MS;
}

/* No notice came back with the panel */
static bool no_notice(char *note, size_t size)
{
	snprintk(note, size, "notices gone %u", s_seen.gone_count);
	return notice_gone() && !s_seen.view && s_seen.gone_count == 2;
}

/* A swipe across the root to the app named, whose home page has no crown target */
#define SWIPE_TO(app_) \
	{ .what = "swipe to " app_, .event = WS_SWIPE, .layer = "root", .app = (app_) }

/* A tap on hello3's button id_ that leaves a page of hello3's at depth_ shown, under layer_: the
 * app layer, or the root for the home page */
#define HELLO3_TAP(what_, id_, layer_, depth_, target_) \
	{ .what = (what_),                              \
	  .event = WS_TAP,                              \
	  .id = (id_),                                  \
	  .layer = (layer_),                            \
	  .app = "hello3",                              \
	  .depth = (depth_),                            \
	  .target = (target_) }

/* A turn of the second page's list, 56 px a detent: taken by the app layer, and felt as the list
 * passes its detents, or last as it runs past its end */
#define SECOND_TURN(what_, detents_, value_, end_, pulse_) \
	{ .what = (what_),                                 \
	  .event = WS_TURN,                                \
	  .contacts = WS_DETENTS(detents_),                \
	  .taker = "app",                                  \
	  .layer = "app",                                  \
	  .app = "hello3",                                 \
	  .depth = 1,                                      \
	  .target = ws_page_root,                          \
	  .value = (value_),                               \
	  .from_end = (end_),                              \
	  .pulse = (pulse_),                               \
	  .several = true }

/* A notice shown on the second page, at the end of its list */
#define SECOND_NOTICE(what_, action_, check_) \
	{ .what = (what_),                    \
	  .event = WS_ACTION,                 \
	  .layer = "app",                     \
	  .app = "hello3",                    \
	  .depth = 1,                         \
	  .target = ws_page_root,             \
	  .from_end = true,                   \
	  .check = (check_),                  \
	  .action = (action_),                \
	  .until = notice_up }

static const struct ws_step s_steps[] = {
	SWIPE_TO("hello0"),
	SWIPE_TO("hello1"),
	SWIPE_TO("hello2"),
	{ .what = "swipe to hello3",
	  .event = WS_SWIPE,
	  .layer = "root",
	  .app = "hello3",
	  .target = ws_page_root },
	/* 1: the back button closes the second page, silently */
	HELLO3_TAP("1 tap next", "next", "app", 1, ws_page_root),
	HELLO3_TAP("1 tap back", "back", "root", 0, ws_page_root),
	/* 2: so does an edge swipe, from where the crown turned the list to */
	HELLO3_TAP("2 tap next", "next", "app", 1, ws_page_root),
	SECOND_TURN("2 second turn +2", 2, 112, false, "detent"),
	{ .what = "2 edge swipe back",
	  .event = WS_EDGE_SWIPE,
	  .layer = "root",
	  .app = "hello3",
	  .target = ws_page_root },
	/* 3: the second page keeps its state under the pickers page, and closes from it */
	HELLO3_TAP("3 tap next", "next", "app", 1, ws_page_root),
	SECOND_TURN("3 second turn +40", 40, 0, true, "edge"),
	HELLO3_TAP("3 tap pickers", "pickers", "app", 2, "hour"),
	{ .what = "3 pickers nothing",
	  .event = WS_NOTHING,
	  .layer = "app",
	  .app = "hello3",
	  .depth = 2,
	  .target = "hour" },
	{ .what = "3 edge swipe back",
	  .event = WS_EDGE_SWIPE,
	  .layer = "app",
	  .app = "hello3",
	  .depth = 1,
	  .target = ws_page_root,
	  .from_end = true },
	SECOND_TURN("3 second turn -40", -40, 0, false, "edge"),
	HELLO3_TAP("3 tap back", "back", "root", 0, ws_page_root),
	/* 4: the notice, over the pickers button at the end of the second page's list */
	HELLO3_TAP("4 tap next", "next", "app", 1, ws_page_root),
	SECOND_TURN("4 second turn +40", 40, 0, true, "edge"),
	SECOND_NOTICE("4 notice settings", show_settings, first_notice),
	SECOND_NOTICE("4 notice cancel", show_cancel, replaced),
	{ .what = "4 tap notice",
	  .event = WS_TAP,
	  .layer = "app",
	  .app = "hello3",
	  .depth = 2,
	  .target = "hour",
	  .at = notice_middle,
	  .check = tapped },
	{ .what = "4 notice goes",
	  .event = WS_NOTHING,
	  .layer = "app",
	  .app = "hello3",
	  .depth = 2,
	  .target = "hour",
	  .check = gone_by_itself,
	  .until = notice_gone,
	  .settle_ms = NOTICE_MS + 3000 },
	/* 5: the panel turns off by itself, and the notice goes with it; the crown lights it again,
	 * and does nothing else */
	{ .what = "5 notice, dark",
	  .event = WS_ACTION,
	  .layer = "app",
	  .app = "hello3",
	  .depth = 2,
	  .target = "hour",
	  .check = gone_with_panel,
	  .action = show_before_dark,
	  .until = notice_gone,
	  .panel = WS_DARK,
	  .settle_ms = DARK_MS },
	{ .what = "5 crown press wakes",
	  .event = WS_PRESS,
	  .layer = "app",
	  .app = "hello3",
	  .depth = 2,
	  .target = "hour",
	  .check = no_notice,
	  .panel = WS_LIT_AGAIN },
};

const struct ws_test ws_table = {
	.name = "page close test",
	.steps = s_steps,
	.nsteps = ARRAY_SIZE(s_steps),
};
