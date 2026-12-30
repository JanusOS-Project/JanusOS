// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The page crown test of docs/architecture/input.md, "Page crown test on the watch", for the
 * development RAM image of the HK10 Pro Max+ only (-DJANUS_TEST_RAM_STEPS=crown_pages): the 22
 * rows of its sequence on hello3's pages, with the swipes and taps between them, as steps of the
 * watch step runner (watch_steps.h). Each row's window must show its delivery, the layer on top,
 * the active target and its value, and its pulses; "end" is the second page's last scroll
 * position, as each window reads it.
 */
#include "../watch_steps.h"

#include <zephyr/sys/util.h>

#ifndef CONFIG_JANUS_TEST_APPS
#error "This watch test goes to the tests' applications: add -DCONFIG_JANUS_TEST_APPS=y"
#endif

/* A turn on a page of hello3's stack: taken by the app layer. Of more than a detent or an option
 * several pulses may come, the last of them pulse_ */
#define PAGE_TURN(what_, contacts_, depth_, target_, value_, end_, pulse_) \
	{ .what = (what_),                                                 \
	  .event = WS_TURN,                                                \
	  .contacts = (contacts_),                                         \
	  .taker = "app",                                                  \
	  .layer = "app",                                                  \
	  .app = "hello3",                                                 \
	  .depth = (depth_),                                               \
	  .target = (target_),                                             \
	  .value = (value_),                                               \
	  .from_end = (end_),                                              \
	  .pulse = (pulse_),                                               \
	  .several = (contacts_) > WS_OPTIONS(1) }

/* A swipe across the root to the app named, whose home page has no crown target */
#define SWIPE_TO(app_) \
	{ .what = "swipe to " app_, .event = WS_SWIPE, .layer = "root", .app = (app_) }

static const struct ws_step s_steps[] = {
	/* 1: the face has no crown target and leaves the turn */
	{ .what = "1 face turn +1", .event = WS_TURN, .contacts = WS_DETENTS(1), .layer = "root" },
	SWIPE_TO("hello0"),
	SWIPE_TO("hello1"),
	SWIPE_TO("hello2"),
	{ .what = "swipe to hello3",
	  .event = WS_SWIPE,
	  .layer = "root",
	  .app = "hello3",
	  .target = ws_page_root },
	/* 2, 3: the home page's Scroll fits the screen: it gives and comes back, felt as an end,
	 * and then no more */
	{ .what = "2 home turn +1",
	  .event = WS_TURN,
	  .contacts = WS_DETENTS(1),
	  .taker = "root",
	  .layer = "root",
	  .app = "hello3",
	  .target = ws_page_root,
	  .pulse = "edge" },
	{ .what = "3 home turn +1",
	  .event = WS_TURN,
	  .contacts = WS_DETENTS(1),
	  .taker = "root",
	  .layer = "root",
	  .app = "hello3",
	  .target = ws_page_root },
	{ .what = "tap next",
	  .event = WS_TAP,
	  .id = "next",
	  .layer = "app",
	  .app = "hello3",
	  .depth = 1,
	  .target = ws_page_root },
	/* 4 to 8: the second page's list, 56 px a detent, past its end and back to it, where
	 * another turn is not felt; and back and forth, which is */
	PAGE_TURN("4 second turn +2", WS_DETENTS(2), 1, ws_page_root, 112, false, "detent"),
	PAGE_TURN("5 second turn +40", WS_DETENTS(40), 1, ws_page_root, 0, true, "edge"),
	PAGE_TURN("6 second turn +1", WS_DETENTS(1), 1, ws_page_root, 0, true, NULL),
	PAGE_TURN("7 second turn -1", WS_DETENTS(-1), 1, ws_page_root, -56, true, "detent"),
	PAGE_TURN("8 second turn +1", WS_DETENTS(1), 1, ws_page_root, 0, true, "detent"),
	{ .what = "tap pickers",
	  .event = WS_TAP,
	  .id = "pickers",
	  .layer = "app",
	  .app = "hello3",
	  .depth = 2,
	  .target = "hour" },
	/* 9 to 11: the hour, the default, wraps across its ends without an edge */
	{ .what = "9 pickers nothing",
	  .event = WS_NOTHING,
	  .layer = "app",
	  .app = "hello3",
	  .depth = 2,
	  .target = "hour" },
	PAGE_TURN("10 pickers turn -1", WS_OPTIONS(-1), 2, "hour", 23, false, "detent"),
	PAGE_TURN("11 pickers turn +1", WS_OPTIONS(1), 2, "hour", 0, false, "detent"),
	/* 12: a tap selects the level, silently */
	{ .what = "12 pickers tap level",
	  .event = WS_TAP,
	  .id = "level",
	  .layer = "app",
	  .app = "hello3",
	  .depth = 2,
	  .target = "level",
	  .value = 1 },
	/* 13 to 18: the level's start, felt once; a pulse at every second option; the end */
	PAGE_TURN("13 pickers turn -1", WS_OPTIONS(-1), 2, "level", 1, false, "edge"),
	PAGE_TURN("14 pickers turn -1", WS_OPTIONS(-1), 2, "level", 1, false, NULL),
	PAGE_TURN("15 pickers turn +1", WS_OPTIONS(1), 2, "level", 2, false, NULL),
	PAGE_TURN("16 pickers turn +1", WS_OPTIONS(1), 2, "level", 3, false, "detent"),
	PAGE_TURN("17 pickers turn +2", WS_OPTIONS(2), 2, "level", 5, false, "detent"),
	PAGE_TURN("18 pickers turn +1", WS_OPTIONS(1), 2, "level", 5, false, "edge"),
	/* 19: a tap selects the day, whose options come up under the finger, and changes nothing */
	{ .what = "19 pickers tap day",
	  .event = WS_TAP,
	  .id = "day",
	  .layer = "app",
	  .app = "hello3",
	  .depth = 2,
	  .target = "day",
	  .value = 28 },
	/* 20, 21: one day on by a detent, then past the end of the month */
	PAGE_TURN("20 pickers turn +1", WS_DETENTS(1), 2, "day", 29, false, "detent"),
	PAGE_TURN("21 pickers turn +3", WS_OPTIONS(3), 2, "day", 1, false, "detent"),
	/* 22: the press is the menu's back: the app leaves for the launcher */
	{ .what = "22 pickers crown press",
	  .event = WS_PRESS,
	  .taker = "app",
	  .layer = "launcher",
	  .app = "hello3" },
};

const struct ws_test ws_table = {
	.name = "crown pages test",
	.steps = s_steps,
	.nsteps = ARRAY_SIZE(s_steps),
};
