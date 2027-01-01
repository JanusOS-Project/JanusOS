// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The watch test of the user interface's speed, docs/architecture/performance.md, for a
 * development image of the HK10 Pro Max+ only (-DJANUS_TEST_RAM_STEPS=ui_speed, with
 * CONFIG_JANUS_GUI_PROFILE and the tests' applications, whose launcher has a grid to drag), from
 * RAM or, with -DJANUS_TEST_STEPS_INSTALLED=ON, from the flash as on a watch in use, as
 * steps of the watch step runner (watch_steps.h): the launcher's grid dragged as the reference,
 * then Settings, the one destination with pages to open, lists to drag and pages to close, those
 * over its root and those over its page General. A page
 * opened for the first time since the boot has 200 ms from the finger's lift to its first motion
 * and 100 ms every time after; a list keeps up with the launcher. One step closes a page and taps
 * the next row while the first still slides away.
 */
#include "../watch_steps.h"

#include "lvgl.h"
#include "osal/osal.h"
#include "wm/page_manager.h"

#include <zephyr/sys/util.h>

#ifndef CONFIG_JANUS_TEST_APPS
#error "This watch test goes to the tests' applications: add -DCONFIG_JANUS_TEST_APPS=y"
#endif

/* The budgets, in ms */
#define FIRST 200
#define AGAIN 100
/* The window of the launcher's grid dragged */
#define REFERENCE 2

/* The pages' titles, in the language of the run */
#if JANUS_TEST_CHINESE
#define SETTINGS "设置"
#define GENERAL	 "通用"
#define ABOUT	 "关于"
#define DATETIME "日期与时间"
#define LANGUAGE "语言"
#else
#define SETTINGS "Settings"
#define GENERAL	 "General"
#define ABOUT	 "About"
#define DATETIME "Date & Time"
#define LANGUAGE "Language"
#endif

/* The middle of Settings' cell, where a finger taps it */
static bool settings_cell(int *x, int *y)
{
	return ws_launcher_icon(WS_SETTINGS, x, y);
}

/* Where a finger taps to close a page and to open the one of the next row, as noted while each
 * was at rest */
static struct {
	int x, y;
} s_back, s_row;

static bool note(const char *id, int *x, int *y)
{
	lv_obj_t *page = pm_settle(), *obj = page ? lv_obj_find_by_name(page, id) : NULL;
	lv_area_t a;

	if (!obj || !lv_obj_is_visible(obj)) {
		return false;
	}
	lv_obj_get_coords(obj, &a);
	*x = (a.x1 + a.x2) / 2;
	*y = (a.y1 + a.y2) / 2;
	return true;
}

static bool row_noted(char *text, size_t size)
{
	ARG_UNUSED(text);
	ARG_UNUSED(size);
	return note("datetime", &s_row.x, &s_row.y);
}

static bool back_noted(char *text, size_t size)
{
	ARG_UNUSED(text);
	ARG_UNUSED(size);
	return note("back", &s_back.x, &s_back.y);
}

/* The chevron tapped, and 100 ms after it, while the page slides away, the row under it: each
 * contact 60 ms. The touches go as they are due, one a turn of the gui thread */
static int back_and_on(void)
{
	static const uint16_t at[] = { 0, 60, 160, 220 };
	static uint32_t began;
	static unsigned sent;
	int rc;

	if (!sent) {
		began = osal_time_ms();
	}
	if (osal_time_ms() - began < at[sent]) {
		return 1;
	}
	rc = sent < 2 ? ws_touch(s_back.x, s_back.y, sent == 0) :
			ws_touch(s_row.x, s_row.y, sent == 2);
	sent++;
	if (!rc && sent < ARRAY_SIZE(at)) {
		return 1;
	}
	sent = 0;
	return rc;
}

/* Settings' root in front */
#define ROOT(what_, event_, within_)                                                     \
	.what = (what_), .event = (event_), .layer = "launched", .front = "preferences", \
	.target = "list", .label = "title", .text = SETTINGS, .respond_ms = (within_)

/* General, or a page of its rows over it, in front, its target_ the crown's */
#define PAGE(what_, event_, depth_, title_, target_)                                 \
	.what = (what_), .event = (event_), .layer = "app", .front = "preferences",  \
	.depth = (depth_), .target = (target_), .any_value = true, .label = "title", \
	.text = (title_)

#define OPEN(what_, id_, title_, target_, within_, check_)                               \
	{ PAGE(what_, WS_TAP, 2, title_, target_), .id = (id_), .respond_ms = (within_), \
	  .check = (check_) }
#define OPEN_GENERAL(what_, within_, check_)                                                 \
	{ PAGE(what_, WS_TAP, 1, GENERAL, "list"), .id = "general", .respond_ms = (within_), \
	  .check = (check_) }
#define BACK(what_) { PAGE(what_, WS_TAP, 1, GENERAL, "list"), .id = "back", .respond_ms = AGAIN }

/* The list of the page in front dragged */
#define DRAG(what_, event_, title_) { PAGE(what_, event_, 2, title_, "list"), .pace_as = REFERENCE }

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

static const struct ws_step s_steps[] = {
	PRESS("1 face crown press", "root", "launcher", FIRST),
	GRID("2 drag the grid up", WS_DRAG_UP),
	GRID("3 drag the grid down", WS_DRAG_DOWN),
	{ ROOT("4 tap settings", WS_TAP, FIRST), .at = settings_cell },
	{ ROOT("5 settings turn +40", WS_TURN, 0), .contacts = WS_DETENTS(40), .taker = "launched",
	  .from_end = true, .pulse = "edge", .several = true },
	OPEN_GENERAL("6 tap general", FIRST, row_noted),
	OPEN("7 tap about", "about", ABOUT, "list", FIRST, back_noted),
	DRAG("8 drag about up", WS_DRAG_UP, ABOUT),
	DRAG("9 drag about down", WS_DRAG_DOWN, ABOUT),
	BACK("10 tap back"),
	OPEN("11 tap date", "datetime", DATETIME, "list", FIRST, NULL),
	BACK("12 tap back"),
	OPEN("13 tap language", "language", LANGUAGE, "list", FIRST, NULL),
	BACK("14 tap back"),
	/* Everything has been open once */
	OPEN("15 tap about", "about", ABOUT, "list", AGAIN, NULL),
	{ PAGE("16 back and date", WS_ACTION, 2, DATETIME, "list"), .action = back_and_on,
	  .respond_ms = AGAIN },
	BACK("17 tap back"),
	OPEN("18 tap language", "language", LANGUAGE, "list", AGAIN, NULL),
	BACK("19 tap back"),
	OPEN("20 tap date", "datetime", DATETIME, "list", AGAIN, NULL),
	BACK("21 tap back"),
	{ ROOT("22 tap back again", WS_TAP, AGAIN), .id = "back", .from_end = true },
	OPEN_GENERAL("23 tap general", AGAIN, NULL),
	PRESS("24 general press", "app", "launcher", AGAIN),
	{ ROOT("25 tap settings", WS_TAP, AGAIN), .at = settings_cell },
	PRESS("26 settings press", "launched", "launcher", AGAIN),
	/* The first press slides the grid back to the face's cell, the second opens the face */
	PRESS("27 launcher press", "launcher", "launcher", 0),
	PRESS("28 launcher press", "launcher", "root", AGAIN),
};

const struct ws_test ws_table = {
	.name = "ui speed test",
	.steps = s_steps,
	.nsteps = ARRAY_SIZE(s_steps),
};
