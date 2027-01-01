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
 * and the launcher at rest: from the face with that one's icon in the middle and Settings' beside
 * it, and from Settings with that one's.
 */
#include "../watch_steps.h"

#include <zephyr/sys/util.h>

/* The watch face's icon is drawn left of Settings', on one line */
static bool side_by_side(void)
{
	int fx, fy, sx, sy;

	return ws_launcher_icon(NULL, &fx, &fy) && ws_launcher_icon(WS_SETTINGS, &sx, &sy) &&
	       fx < sx && fy == sy;
}

static bool at_face(char *note, size_t size)
{
	return ws_launcher_rests(NULL, note, size) && side_by_side();
}

static bool at_settings(char *note, size_t size)
{
	return ws_launcher_rests(WS_SETTINGS, note, size) && side_by_side();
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
	  .check = at_face }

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

/* The press on a launched destination is its back: the launcher, as it was under it */
#define SETTINGS_PRESS(what_, tap_) \
	{ .what = (what_),          \
	  .event = WS_PRESS,        \
	  .taker = "launched",      \
	  .layer = "launcher",      \
	  .front = ws_none,         \
	  .check = at_settings,     \
	  .view = (tap_) }

/* What the launcher takes, and leaves the face for */
#define FACE_BY(what_, event_) \
	.what = (what_), .event = (event_), .taker = "launcher", .layer = "root", .front = ws_none
#define FACE(what_, event_) { FACE_BY(what_, event_) }

static const struct ws_step s_steps[] = {
	FACE_PRESS("1 face crown press"),
	TAP_SETTINGS("2 tap settings"),
	SETTINGS_PRESS("3 settings crown press", 2),
	/* 4: one press goes back to the face's icon and opens the face */
	FACE("4 launcher crown press", WS_PRESS),
	FACE_PRESS("5 face crown press"),
	/* 6: a turn through the zoom's whole travel, past where it opens the watch face: one
	 * detent for the turn */
	{ FACE_BY("6 launcher turn +7", WS_TURN), .contacts = WS_DETENTS(7), .pulse = "detent" },
	FACE_PRESS("7 face crown press"),
	TAP_SETTINGS("8 tap settings"),
	SETTINGS_PRESS("9 settings crown press", 8),
	FACE("10 launcher crown press", WS_PRESS),
};

const struct ws_test ws_table = {
	.name = "launcher settings test",
	.steps = s_steps,
	.nsteps = ARRAY_SIZE(s_steps),
};
