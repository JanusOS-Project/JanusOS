// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The watch test of Settings as a launcher destination, docs/architecture/system-surfaces.md,
 * "Watch test", for the development RAM image of the HK10 Pro Max+ only
 * (-DJANUS_TEST_RAM_STEPS=launcher_settings), as steps of the watch step runner
 * (watch_steps.h): the launcher opens Settings, a system surface, twice by a tap, and the watch
 * face by its crown zoom and by a press, and a crown press returns from Settings each time, as
 * tests/scripts/launcher_settings.bridge and launcher_pair.bridge do on QEMU. Each window must
 * show the layer on top, the destination in front, Settings' title as the image's English has it,
 * and the launcher where it was: its first two icons side by side, as far from the middle.
 */
#include "../watch_steps.h"

#include "gui/honeycomb.h"
#include "lvgl.h"
#include "wm/launcher.h"
#include <zephyr/sys/printk.h>
#include <zephyr/sys/util.h>

/* The launcher at rest, its normal zoom without a preview or a reveal, with the watch face's icon
 * as far left of the middle of the screen as Settings' is right of it. The other destinations are
 * in the rows below. */
static bool side_by_side(char *note, size_t size)
{
	struct launcher_view view = launcher_viewport();
	lv_display_t *disp = lv_display_get_default();
	int fx, fy, sx, sy;

	if (!ws_launcher_icon(NULL, &fx, &fy) || !ws_launcher_icon(WS_SETTINGS, &sx, &sy)) {
		snprintk(note, size, "an icon not drawn");
		return false;
	}
	snprintk(note, size, "face at %d,%d, settings at %d,%d", fx, fy, sx, sy);
	return view.zoom == HONEY_NORMAL_ZOOM && !view.preview && view.reveal < 0 && fx < sx &&
	       fx + sx == lv_display_get_horizontal_resolution(disp) && fy == sy;
}

/* The middle of Settings' icon, where a finger taps it */
static bool settings_icon(int *x, int *y)
{
	return ws_launcher_icon(WS_SETTINGS, x, y);
}

/* The press on the face, which opens the launcher at rest */
#define FACE_PRESS(what_)      \
	{ .what = (what_),     \
	  .event = WS_PRESS,   \
	  .taker = "root",     \
	  .layer = "launcher", \
	  .front = ws_none,    \
	  .check = side_by_side }

/* A tap on Settings' icon, which opens its root */
#define TAP_SETTINGS(what_)       \
	{ .what = (what_),        \
	  .event = WS_TAP,        \
	  .at = settings_icon,    \
	  .layer = "launched",    \
	  .front = "preferences", \
	  .target = "list",       \
	  .label = "title",       \
	  .text = "Settings" }

/* The press on a launched destination is its back: the launcher, as it was */
#define SETTINGS_PRESS(what_)    \
	{ .what = (what_),       \
	  .event = WS_PRESS,     \
	  .taker = "launched",   \
	  .layer = "launcher",   \
	  .front = ws_none,      \
	  .check = side_by_side, \
	  .view = 1 }

static const struct ws_step s_steps[] = {
	FACE_PRESS("1 face crown press"),
	TAP_SETTINGS("2 tap settings"),
	SETTINGS_PRESS("3 settings crown press"),
	/* 4: a turn through the zoom's whole travel, past where it opens the watch face: one
	 * detent for the turn */
	{ .what = "4 launcher turn +7",
	  .event = WS_TURN,
	  .contacts = WS_DETENTS(7),
	  .taker = "launcher",
	  .layer = "root",
	  .front = ws_none,
	  .pulse = "detent" },
	FACE_PRESS("5 face crown press"),
	TAP_SETTINGS("6 tap settings"),
	SETTINGS_PRESS("7 settings crown press"),
	/* 8: one press opens the face */
	{ .what = "8 launcher crown press",
	  .event = WS_PRESS,
	  .taker = "launcher",
	  .layer = "root",
	  .front = ws_none },
};

const struct ws_test ws_table = {
	.name = "launcher settings test",
	.steps = s_steps,
	.nsteps = ARRAY_SIZE(s_steps),
};
