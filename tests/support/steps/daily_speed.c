// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The watch test of the speed of what daily_pages opens, docs/architecture/performance.md, for a
 * development image of the HK10 Pro Max+ only (-DJANUS_TEST_RAM_STEPS=daily_speed, with
 * CONFIG_JANUS_GUI_PROFILE and the tests' applications, whose launcher has a grid to drag), from
 * RAM or, with -DJANUS_TEST_STEPS_INSTALLED=ON, from the flash as on a watch in use, as
 * steps of the watch step runner (watch_steps.h): the control center from the side key's press to
 * its first frame, over the face, the launcher and a session of Breathe; and the frames of its
 * sheet, of Steps under a finger and the crown and of Breathe's flower beside those of
 * the launcher's grid. ui_speed does the same for the launcher and Settings.
 *
 * The center has 100 ms, the first time too, as it is built ahead
 * (docs/architecture/control-center.md). A page that opens has 200 ms for the first time since the
 * boot. The sheet, the pages and the flower keep up with the grid (docs/architecture/breathing.md);
 * but the sheet's frames count over the launcher only, where nothing else draws: over the face a
 * second may fall into the window, and over a session the flower stands still before the sheet
 * comes and goes on after it. What has no budget is logged alone: a detent's way to the first
 * motion, and the start of a session.
 *
 * Last a quick finger draws the center up, first seen some way above the edge as one that comes
 * over the rim is. The table looks itself how far the sheet's edge is from it, at each turn of the
 * gui thread, and its line says when the sheet moved first, from when on it was under the finger,
 * and how far off it was at most and last. What a real finger does CONFIG_JANUS_GESTURE_RECORD
 * prints.
 *
 * A new surface is an OPEN() with the time for the first and a DRAG() or TURN() for what moves.
 */
#include "../watch_steps.h"

#include "apps/apps.h"
#include "datacenter/datacenter.h"
#include "datacenter/fields.h"
#include "gui/breath.h"
#include "gui/transition.h"
#include "lvgl.h"
#include "osal/time.h"
#include "wm/layer.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <zephyr/sys/printk.h>
#include <zephyr/sys/util.h>

#ifndef CONFIG_JANUS_TEST_APPS
#error "This watch test goes to the tests' applications: add -DCONFIG_JANUS_TEST_APPS=y"
#endif

/* The budgets, in ms */
#define FIRST 200
#define AGAIN 100
/* The window of the launcher's grid dragged */
#define REFERENCE 6
/* A tap of Breathe's rhythm, in ms (wm/breathe/breathe.c) */
#define TAP_MS 30
/* How long the side key is held in a breath, and how long after the turn of the breath and ahead of
 * the next one the flower is on its way, in ms */
#define HELD_MS	 100
#define LARGE_MS 1500
/* The finger from below: how far above the edge it is seen first, its way, in px, its speed, in
 * px/s, and the time from a point to the next, in ms. And what it has to get: the sheet, and the
 * sheet's edge no farther off than it goes itself in two frames, so many ms after the touch */
#define RIM_PX	  45
#define WAY_PX	  300
#define SPEED	  1000
#define POINT_MS  10
#define NEAR_PX	  (SPEED * 35 / 1000)
#define DRAWN_MS  120
#define CAUGHT_MS 240
/* How many detents a part of Steps is high (assets/system/steps/root.xml) */
#define STEPS_PART 7
/* How long the pace goes back at most: the last 128 frames (trace/ui.c), in ms */
#define PACE_MS 2300

static bool steps_icon(int *x, int *y)
{
	return ws_launcher_icon("steps", x, y);
}

static bool breathe_icon(int *x, int *y)
{
	return ws_launcher_icon("breathe", x, y);
}

/* The control center is up, or it and its layer are gone */
static bool center_up(void)
{
	return !strcmp(layer_top()->name, "control") && lv_screen_active() != layer_screen();
}

static bool center_gone(void)
{
	return strcmp(layer_top()->name, "control") && lv_screen_active() == layer_screen();
}

/* The breath of the session on the screen; false without one */
static bool breathing(struct breath *b)
{
	const struct apps_desc *breathe = apps_lookup("breathe");
	const struct dc_topic *topic = breathe ? breathe->topics[0] : NULL;
	const struct dc_field *begun = topic ? dc_field_find(topic, "start") : NULL;
	const struct dc_field *state = topic ? dc_field_find(topic, "state") : NULL;
	uint32_t data[32];
	int64_t from, runs;

	if (!begun || !state || topic->size > sizeof(data) ||
	    dc_read(topic, data, topic->size) != DC_OK ||
	    dc_field_get_int(begun, data, &from) != DC_OK ||
	    dc_field_get_int(state, data, &runs) != DC_OK || runs != 1) {
		return false;
	}
	breath_at(b, osal_time_ms() - (uint32_t)from, 1);
	return true;
}

static bool running(void)
{
	struct breath b;

	return breathing(&b);
}

/* What the pace is taken of is the flower as it closes: the window settles once it hardly moves
 * again, close to the end of the breath. The rhythm is silent meanwhile */
static bool flower_moved(void)
{
	struct breath b;

	return breathing(&b) && b.phase == BREATH_OUT && b.gone_ms > PACE_MS;
}

/* A press of the side key while the flower is still large and moves fast: the runner's own come
 * once nothing does. Each of its frames changes what is under the center */
static int press_in_breath(void)
{
	static uint32_t down;
	struct breath b;

	if (down) {
		if (osal_time_ms() - down < HELD_MS) {
			return 1;
		}
		down = 0;
		return ws_side_key(false);
	}
	if (!breathing(&b)) {
		return -EIO;
	}
	if (b.phase != BREATH_OUT || b.gone_ms < LARGE_MS || b.left_ms < LARGE_MS) {
		return 1;
	}
	down = osal_time_ms();
	return ws_side_key(true) ? -EIO : 1;
}

/* What the sheet did under the finger from below: when it came into sight, and since when it has
 * been near it, in ms after the touch, -1 for never; its distance at most, and last */
static struct {
	int moved, caught, most, last;
} s_sheet;

static void look_at_sheet(int ms, int32_t finger)
{
	int32_t top = tr_sheet_top();
	int apart = (int)(top - finger);

	if (top < 0 || top >= lv_display_get_vertical_resolution(lv_display_get_default())) {
		return;
	}
	if (s_sheet.moved < 0) {
		s_sheet.moved = ms;
	}
	if (abs(apart) > NEAR_PX) {
		s_sheet.caught = -1;
	} else if (s_sheet.caught < 0) {
		s_sheet.caught = ms;
	}
	s_sheet.most = MAX(s_sheet.most, abs(apart));
	s_sheet.last = apart;
}

/* A point is where the finger is by then: one that the gui thread is late for is lost */
static int draw_up(void)
{
	static uint32_t down, next;
	lv_display_t *disp = lv_display_get_default();
	int32_t y = lv_display_get_vertical_resolution(disp) - RIM_PX;
	uint32_t ms;
	int px, rc;

	if (!next) {
		down = osal_time_ms();
		memset(&s_sheet, 0, sizeof(s_sheet));
		s_sheet.moved = s_sheet.caught = -1;
	}
	ms = osal_time_ms() - down;
	px = MIN((int)(ms / POINT_MS) * POINT_MS * SPEED / 1000, WAY_PX);
	look_at_sheet((int)ms, y - px);
	if (ms < next) {
		return 1;
	}
	next = (ms / POINT_MS + 1) * POINT_MS;
	rc = ws_touch(lv_display_get_horizontal_resolution(disp) / 2 + px / 20, y - px,
		      px < WAY_PX);
	if (!rc && px < WAY_PX) {
		return 1;
	}
	next = 0;
	if (rc) {
		(void)ws_touch(0, 0, false);
	}
	return rc;
}

static bool followed(char *note, size_t size)
{
	snprintk(note, size, "drawn %d ms, caught %d ms, off %d, last %d px", s_sheet.moved,
		 s_sheet.caught, s_sheet.most, s_sheet.last);
	return s_sheet.moved >= 0 && s_sheet.moved <= DRAWN_MS && s_sheet.caught >= 0 &&
	       s_sheet.caught <= CAUGHT_MS;
}

/* The control center over the destination front_, and what is under it as it goes. pace_ is the
 * window whose frames the sheet's are held against, or 0 */
#define CENTER(what_, front_, pace_, ...) \
	{ .what = (what_),                \
	  .event = WS_SIDE_PRESS,         \
	  .layer = "control",             \
	  .front = (front_),              \
	  .target = "list",               \
	  .until = center_up,             \
	  .respond_ms = AGAIN,            \
	  .pace_as = (pace_),             \
	  __VA_ARGS__ }
#define UNDER(what_, layer_, front_, pace_, ...) \
	{ .what = (what_),                       \
	  .event = WS_SIDE_PRESS,                \
	  .taker = "control",                    \
	  .layer = (layer_),                     \
	  .front = (front_),                     \
	  .until = center_gone,                  \
	  .respond_ms = AGAIN,                   \
	  .pace_as = (pace_),                    \
	  __VA_ARGS__ }

/* A press of the crown that leaves the launcher or the face on top, no destination in front */
#define PRESS(what_, taker_, layer_, within_) \
	{ .what = (what_),                    \
	  .event = WS_PRESS,                  \
	  .taker = (taker_),                  \
	  .layer = (layer_),                  \
	  .front = ws_none,                   \
	  .respond_ms = (within_) }

/* The launcher's grid dragged */
#define GRID(what_, event_) \
	{ .what = (what_), .event = (event_), .layer = "launcher", .front = ws_none }

/* The page of a destination that the launcher opened */
#define IN_APP(what_, event_, name_, target_, ...) \
	{ .what = (what_),                         \
	  .event = (event_),                       \
	  .layer = "launched",                     \
	  .front = (name_),                        \
	  .target = (target_),                     \
	  .any_value = true,                       \
	  __VA_ARGS__ }
#define OPEN(what_, icon_, name_, target_) \
	IN_APP(what_, WS_TAP, name_, target_, .at = (icon_), .respond_ms = FIRST)

/* The content of Steps dragged, or turned by so many parts */
#define DRAG(what_, event_) IN_APP(what_, event_, "steps", "pages", .pace_as = REFERENCE)
#define TURN(what_, parts_)                                                                     \
	IN_APP(what_, WS_TURN, "steps", "pages", .contacts = WS_DETENTS((parts_) * STEPS_PART), \
	       .taker = "launched", .pulse = "detent", .several = true, .pace_as = REFERENCE)

/* What falls into a window of a session of its rhythm */
#define RHYTHM .score = WS_ANY, .score_ms = TAP_MS

static const struct ws_step s_steps[] = {
	CENTER("1 face side key", ws_none, 0),
	UNDER("2 side key again", "root", ws_none, 0),
	CENTER("3 face side key", ws_none, 0),
	UNDER("4 side key again", "root", ws_none, 0),
	PRESS("5 face crown press", "root", "launcher", FIRST),
	GRID("6 drag the grid up", WS_DRAG_UP),
	GRID("7 drag the grid down", WS_DRAG_DOWN),
	CENTER("8 launcher side key", ws_none, REFERENCE),
	UNDER("9 side key again", "launcher", ws_none, REFERENCE),
	CENTER("10 launcher side key", ws_none, REFERENCE),
	UNDER("11 side key again", "launcher", ws_none, REFERENCE),
	OPEN("12 tap steps", steps_icon, "steps", "pages"),
	DRAG("13 drag today up", WS_DRAG_UP),
	TURN("14 hours", 1),
	DRAG("15 drag hours down", WS_DRAG_DOWN),
	TURN("16 days", 1),
	TURN("17 hours", -1),
	TURN("18 today", -1),
	PRESS("19 steps press", "launched", "launcher", AGAIN),
	OPEN("20 tap breathe", breathe_icon, "breathe", "minutes"),
	IN_APP("21 tap start", WS_TAP, "breathe", NULL, .id = "start", .until = running, RHYTHM),
	IN_APP("22 breathing out", WS_NOTHING, "breathe", NULL, .until = flower_moved,
	       .settle_ms = 25000, .pace_as = REFERENCE, RHYTHM),
	CENTER("23 breathe side key", "breathe", 0, RHYTHM),
	UNDER("24 side key again", "launched", "breathe", 0, .settle_ms = 10000, RHYTHM),
	{ .what = "25 side key in a breath",
	  .event = WS_ACTION,
	  .action = press_in_breath,
	  .scripted = true,
	  .layer = "control",
	  .front = "breathe",
	  .target = "list",
	  .until = center_up,
	  .settle_ms = 10000,
	  .respond_ms = AGAIN },
	UNDER("26 side key again", "launched", "breathe", 0, .settle_ms = 10000, RHYTHM),
	/* The session ends with its page */
	PRESS("27 breathe press", "launched", "launcher", AGAIN),
	/* The first press slides the grid back to the face's cell, the second opens the face */
	PRESS("28 launcher press", "launcher", "launcher", 0),
	PRESS("29 launcher press", "launcher", "root", AGAIN),
	{ .what = "30 quick finger from below",
	  .event = WS_ACTION,
	  .action = draw_up,
	  .layer = "control",
	  .front = ws_none,
	  .target = "list",
	  .until = center_up,
	  .check = followed },
	UNDER("31 side key again", "root", ws_none, 0),
};

const struct ws_test ws_table = {
	.name = "daily speed test",
	.steps = s_steps,
	.nsteps = ARRAY_SIZE(s_steps),
};
