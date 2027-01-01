// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The watch test of touches as fingers and sleepers make them,
 * docs/architecture/system-surfaces.md, "Watch test", for the development RAM image of the
 * HK10 Pro Max+ only (-DJANUS_TEST_RAM_STEPS=touches), as steps of the watch step runner
 * (watch_steps.h). A contact that stays on the face opens the picker and must not keep the panel
 * lit; the picker goes with the light, and the contact opens nothing once a crown press has lit
 * the panel again, until it has lifted. Then taps that roll, that last, or that land beside a row
 * or in the corner of the screen open and close pages, and a drag that is only a little longer
 * than a tap opens none, as a tap right under a title.
 */
#include "../watch_steps.h"

#include "datacenter/datacenter.h"
#include "datacenter/topics/power.h"
#include "lvgl.h"
#include "osal/time.h"

#include <zephyr/sys/printk.h>
#include <zephyr/sys/util.h>
#include <errno.h>
#include <stdint.h>

/* The longest the panel may take to turn off by itself with a finger on it: the configured
 * timeout, the time the finger counts as use, and a settle's time more */
#define DARK_MS (CONFIG_JANUS_SCREEN_IDLE_MS + CONFIG_JANUS_GESTURE_REST_MS + 3000)

/* A point of a finger's way: when, in ms from its first, where from there, and if it is down */
struct point {
	uint16_t at;
	int16_t dx, dy;
	bool down;
};

/* The farthest a finger goes in a tap, and the shortest drag here, in px */
#define ROLL (CONFIG_JANUS_GESTURE_TAP_PX - 1)
#define PULL (CONFIG_JANUS_GESTURE_TAP_PX + 6)

/* A finger that rolls up as it lifts, at the 60 points a second of the panel */
static const struct point s_roll[] = {
	{ 0, 0, 0, true },    { 17, 0, -5, true },   { 33, 1, -10, true },
	{ 50, 2, -14, true }, { 67, 2, -14, false },
};
/* As far as a tap goes, in a third of a second */
static const struct point s_slow[] = {
	{ 0, 0, 0, true },	{ 100, 4, 0, true },	 { 200, 11, 0, true },
	{ 300, ROLL, 0, true }, { 330, ROLL, 0, false },
};
static const struct point s_pull[] = {
	{ 0, 0, 0, true },	  { 50, 0, -9, true },	   { 100, 0, -18, true },
	{ 150, 0, -PULL, true },  { 200, 0, -PULL, true }, { 250, 0, -PULL, true },
	{ 300, 0, -PULL, false },
};
/* A finger, or an arm, that comes to lie on the face and stays */
static const struct point s_lie[] = {
	{ 0, 0, 0, true },
	{ CONFIG_JANUS_GESTURE_HOLD_MS + 200, 0, 0, true },
};
/* It moves a little, stays as long as a hold takes, and leaves */
static const struct point s_leave[] = {
	{ 0, 0, 0, true },
	{ 50, 10, 13, true },
	{ CONFIG_JANUS_GESTURE_HOLD_MS + 250, 10, 13, true },
	{ CONFIG_JANUS_GESTURE_HOLD_MS + 300, 10, 13, false },
};
static const struct point s_hold[] = {
	{ 0, 0, 0, true },
	{ CONFIG_JANUS_GESTURE_HOLD_MS + 200, 0, 0, true },
	{ CONFIG_JANUS_GESTURE_HOLD_MS + 250, 0, 0, false },
};

static uint32_t s_lies; /* osal_time_ms() as the finger that stays went down */

/* A finger's way from x, y, a point as it is due, as ws_step::action returns */
static int go(const struct point *way, size_t n, int x, int y)
{
	static uint32_t began;
	static size_t sent;
	int rc;

	if (!sent)
		began = osal_time_ms();
	if (osal_time_ms() - began < way[sent].at)
		return 1;
	rc = ws_touch(x + way[sent].dx, y + way[sent].dy, way[sent].down);
	sent++;
	if (!rc && sent < n)
		return 1;
	sent = 0;
	/* A finger left on the panel after a report that was refused would hold the rest */
	if (rc)
		(void)ws_touch(x, y, false);
	return rc;
}

static int32_t middle_x(void)
{
	return lv_display_get_horizontal_resolution(lv_display_get_default()) / 2;
}

static int32_t middle_y(void)
{
	return lv_display_get_vertical_resolution(lv_display_get_default()) / 2;
}

#define GO(way_, x_, y_) go(way_, ARRAY_SIZE(way_), x_, y_)

static int lie(void)
{
	if (!s_lies)
		s_lies = osal_time_ms();
	return GO(s_lie, middle_x(), middle_y());
}

static int leave(void)
{
	return GO(s_leave, middle_x(), middle_y());
}

static int hold(void)
{
	return GO(s_hold, middle_x(), middle_y());
}

/* The panel's screen timeout in ms as the port takes it (ports/port_default.c) */
static uint32_t timeout(void)
{
	struct dc_power_profile profile;

	if (dc_read(&dc_power_profile, &profile, sizeof(profile)) == DC_OK && profile.timeout_s)
		return profile.timeout_s * 1000U;
	return CONFIG_JANUS_SCREEN_IDLE_MS;
}

/* The panel went dark although the finger was still there, and not later than it may */
static bool dark_in_time(char *note, size_t size)
{
	uint32_t after = osal_time_ms() - s_lies;

	snprintk(note, size, "dark %u ms after the finger came", after);
	return after >= timeout() && after <= timeout() + CONFIG_JANUS_GESTURE_REST_MS + 1000;
}

/* The place of a row of Settings' root or of General, at rest */
static bool row(const char *id, lv_area_t *a)
{
	lv_obj_t *obj = lv_obj_find_by_name(lv_screen_active(), id);

	if (!obj || !lv_obj_is_visible(obj))
		return false;
	lv_obj_get_coords(obj, a);
	return true;
}

static int on_row(const struct point *way, size_t n, const char *id)
{
	static int32_t x, y;
	static bool found;
	lv_area_t a;
	int rc;

	/* Where it was as the finger came, as the list may move under it */
	if (!found) {
		if (!row(id, &a))
			return -ENOENT;
		x = (a.x1 + a.x2) / 2;
		y = (a.y1 + a.y2) / 2;
		found = true;
	}
	rc = go(way, n, x, y);
	found = rc > 0;
	return rc;
}

#define ON_ROW(name_, way_, id_)                            \
	static int name_(void)                              \
	{                                                   \
		return on_row(way_, ARRAY_SIZE(way_), id_); \
	}

ON_ROW(roll_general, s_roll, "general")
ON_ROW(roll_about, s_roll, "about")
ON_ROW(roll_date, s_roll, "datetime")
ON_ROW(roll_language, s_roll, "language")
ON_ROW(slow_date, s_slow, "datetime")
ON_ROW(pull_date, s_pull, "datetime")

/* Settings' icon in the launcher, by a finger that rolls and pulls the grid along */
static int roll_settings(void)
{
	static int x, y;
	static bool found;
	int rc;

	if (!found && !ws_launcher_icon(WS_SETTINGS, &x, &y))
		return -ENOENT;
	found = true;
	rc = GO(s_roll, x, y);
	found = rc > 0;
	return rc;
}

/* In the gap over a row, nearer to it than to the one above */
static bool above_date(int *x, int *y)
{
	lv_area_t a;

	if (!row("datetime", &a))
		return false;
	*x = (a.x1 + a.x2) / 2;
	*y = a.y1 - 3;
	return true;
}

/* Beside a row, between it and the edge of the screen */
static bool beside_language(int *x, int *y)
{
	lv_area_t a;

	if (!row("language", &a))
		return false;
	*x = a.x2 + 4;
	*y = (a.y1 + a.y2) / 2;
	return true;
}

/* Right under the title of Settings' root, where the pages below it have their chevron, as who
 * goes on tapping that does */
static bool under_title(int *x, int *y)
{
	lv_area_t a;

	if (!row("title", &a))
		return false;
	*x = (a.x1 + a.x2) / 2;
	*y = a.y2 + 2;
	return true;
}

/* The corner of the screen, for the chevron of a page */
static bool corner(int *x, int *y)
{
	*x = 3;
	*y = 3;
	return true;
}

/* The face, after the crown has lit the panel */
#define WAKE(what_) { .what = (what_), .event = WS_PRESS, .layer = "root", .panel = WS_LIT_AGAIN }

/* The panel goes dark by itself, and the picker with it */
#define DARK(what_, check_)    \
	{ .what = (what_),     \
	  .event = WS_NOTHING, \
	  .layer = "root",     \
	  .check = (check_),   \
	  .panel = WS_DARK,    \
	  .settle_ms = DARK_MS }

/* Settings' root in front, its list at its end */
#define ROOT(what_, event_)                                                              \
	.what = (what_), .event = (event_), .layer = "launched", .front = "preferences", \
	.target = "list", .any_value = true, .label = "title", .text = "Settings"

/* A page of Settings in front: General, whose list may have been dragged, or one over that */
#define PAGE(what_, event_, depth_, title_)                                         \
	.what = (what_), .event = (event_), .layer = "app", .front = "preferences", \
	.depth = (depth_), .target = "list", .any_value = true, .label = "title", .text = (title_)

#define BACK(what_) { PAGE(what_, WS_TAP, 1, "General"), .at = corner }

/* A press of the crown that leaves the launcher or the face on top, no destination in front */
#define PRESS(what_, taker_, layer_) \
	{ .what = (what_),           \
	  .event = WS_PRESS,         \
	  .taker = (taker_),         \
	  .layer = (layer_),         \
	  .front = ws_none }

static const struct ws_step s_steps[] = {
	/* 1: an arm on the face */
	{ .what = "1 finger stays", .event = WS_ACTION, .layer = "picker", .action = lie },
	DARK("1 dark under it", dark_in_time),
	WAKE("1 crown press wakes"),
	{ .what = "1 finger leaves", .event = WS_ACTION, .layer = "root", .action = leave },
	/* 2: the next one is a finger again */
	{ .what = "2 hold", .event = WS_ACTION, .layer = "picker", .action = hold },
	DARK("2 dark", NULL),
	WAKE("2 crown press wakes"),
	/* 3: taps that roll */
	PRESS("3 face crown press", "root", "launcher"),
	{ ROOT("3 roll settings", WS_ACTION), .action = roll_settings },
	{ ROOT("3 settings turn +40", WS_TURN), .contacts = WS_DETENTS(40), .taker = "launched",
	  .pulse = "edge", .several = true },
	{ PAGE("3 roll general", WS_ACTION, 1, "General"), .action = roll_general },
	{ PAGE("3 roll about", WS_ACTION, 2, "About"), .action = roll_about },
	BACK("3 tap corner"),
	{ PAGE("3 roll date", WS_ACTION, 2, "Date & Time"), .action = roll_date },
	BACK("3 tap corner"),
	{ PAGE("3 roll language", WS_ACTION, 2, "Language"), .action = roll_language },
	BACK("3 tap corner"),
	{ PAGE("3 slow date", WS_ACTION, 2, "Date & Time"), .action = slow_date },
	BACK("3 tap corner"),
	/* 4: a drag is none */
	{ PAGE("4 pull date", WS_ACTION, 1, "General"), .action = pull_date },
	/* 5: taps beside a row */
	{ PAGE("5 tap above date", WS_TAP, 2, "Date & Time"), .at = above_date },
	BACK("5 tap corner"),
	{ PAGE("5 tap beside language", WS_TAP, 2, "Language"), .at = beside_language },
	BACK("5 tap corner"),
	{ ROOT("5 tap corner again", WS_TAP), .at = corner },
	/* The title is not a row */
	{ ROOT("5 tap under the title", WS_TAP), .at = under_title },
	/* Out of Settings, and to the face */
	PRESS("6 settings press", "launched", "launcher"),
	PRESS("6 launcher press", "launcher", "root"),
};

const struct ws_test ws_table = {
	.name = "touches test",
	.steps = s_steps,
	.nsteps = ARRAY_SIZE(s_steps),
};
