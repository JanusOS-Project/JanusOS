// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The watch test of the launcher's preview, docs/architecture/window-management.md, for the
 * development RAM image of the HK10 Pro Max+ only (-DJANUS_TEST_RAM_STEPS=launcher_preview), as
 * steps of the watch step runner (watch_steps.h). The crown opens the launcher and turns into the
 * face at the paces people turn it, from a grid that rests and from one that still opens, and each
 * time the face's picture has to show in the icon's place before the face is entered. So it goes
 * with Settings, which the grid with the tests' applications can have in its middle and whose page
 * is built anew in each turn: a quick one would be over before that, and the page then grows out of
 * the icon later. A window notes how many of its turns had no picture, and how long the longest one
 * showed the grid alone.
 */
#include "../watch_steps.h"

#include "gui/honeycomb.h"
#include "osal/time.h"
#include "wm/launcher.h"
#include "wm/layer.h"

#include <zephyr/sys/printk.h>
#include <zephyr/sys/util.h>
#include <errno.h>
#include <stdint.h>
#include <string.h>

#ifndef CONFIG_JANUS_TEST_APPS
#error "This watch test goes to the tests' applications: add -DCONFIG_JANUS_TEST_APPS=y"
#endif

#define TIMES 4
/* The contacts that take the launcher into the middle icon, and some more, as a finger does */
#define CONTACTS 22
#define PRESS_MS 65
/* From this zoom on the picture shows (gui/widgets/honeycomb.c, PREVIEW_START), and some px more */
#define SHOWS (HONEY_NORMAL_ZOOM + 50)
/* The longest a turn may take to enter the page once it is over */
#define LONGEST_MS 1500

/* A turn: the layer of the page it leaves and enters, how long after the press that opens the
 * launcher it comes, and the time from contact to contact */
struct pace {
	const char *page;
	uint16_t rest, gap;
};

static struct {
	unsigned stage, done, missed;
	int sent;
	uint32_t at; /* when the stage began */
	uint32_t alone; /* since when the grid shows alone where the picture should be, or 0 */
	uint32_t longest;
	bool shown;
} s;

static void next(unsigned stage)
{
	s.stage = stage;
	s.at = osal_time_ms();
}

static bool on_top(const char *name)
{
	const struct layer *top = layer_top();

	return !strcmp(top ? top->name : "root", name);
}

/* What the turn shows now */
static void look(uint32_t now)
{
	struct launcher_view v = launcher_viewport();

	if (v.preview > 0)
		s.shown = true;
	if (s.shown || v.zoom < SHOWS || !on_top("launcher"))
		return;
	if (!s.alone)
		s.alone = now;
	s.longest = MAX(s.longest, now - s.alone);
}

/* The launcher opened by a press and left by a turn at a pace, TIMES times */
static int enter(const struct pace *p)
{
	uint32_t now = osal_time_ms(), waited = now - s.at;
	int due, rc = 0;

	switch (s.stage) {
	case 0: /* A new window */
		s.done = s.missed = 0;
		s.longest = 0;
		next(1);
		return ws_crown_key(true) ? -EIO : 1;
	case 1:
		if (waited < PRESS_MS)
			return 1;
		s.sent = 0;
		s.alone = 0;
		s.shown = false;
		next(2);
		return ws_crown_key(false) ? -EIO : 1;
	case 2:
		if (waited < p->rest)
			return 1;
		look(now);
		/* The contacts that are due by now, as many as a turn of the gui thread is late */
		due = MIN((int)((waited - p->rest) / p->gap) + 1, CONTACTS) - s.sent;
		if (due > 0) {
			rc = ws_crown(due, (s.sent + due) / 4 - s.sent / 4);
			s.sent += due;
		}
		if (rc || waited > (uint32_t)(p->rest + CONTACTS * p->gap + LONGEST_MS))
			break;
		if (s.sent < CONTACTS || !on_top(p->page) || launcher_animating())
			return 1;
		s.missed += !s.shown;
		next(++s.done < TIMES ? 3 : 0);
		return s.stage ? 1 : 0;
	default: /* The page rests before the next one */
		if (waited < 700)
			return 1;
		next(1);
		return ws_crown_key(true) ? -EIO : 1;
	}
	s.stage = 0;
	return rc ? rc : -ETIMEDOUT;
}

static bool shown(char *note, size_t size)
{
	snprintk(note, size, "%u of %u without, %u ms alone", s.missed, s.done, s.longest);
	return s.done == TIMES && !s.missed;
}

/* The middle of Settings' cell, where a finger taps it */
static bool settings_cell(int *x, int *y)
{
	return ws_launcher_icon(WS_SETTINGS, x, y);
}

#define PACE(name_, page_, rest_, gap_)                              \
	static int name_(void)                                       \
	{                                                            \
		static const struct pace p = { page_, rest_, gap_ }; \
		return enter(&p);                                    \
	}

PACE(slowest, "root", 1500, 120)
PACE(slow, "root", 1500, 70)
PACE(steady, "root", 1500, 40)
PACE(quick, "root", 1500, 14)
PACE(soon, "root", 200, 24)
PACE(at_once, "root", 45, 24)
PACE(settings_slow, "launched", 1500, 70)
PACE(settings_steady, "launched", 1500, 40)

/* What is left of a turn that enters a page goes to the page, whose list may be anywhere then */
#define TURNS_IN(what_, layer_, target_, action_) \
	{ .what = (what_),                        \
	  .event = WS_ACTION,                     \
	  .action = (action_),                    \
	  .scripted = true,                       \
	  .layer = (layer_),                      \
	  .target = (target_),                    \
	  .any_value = true,                      \
	  .settle_ms = 40000,                     \
	  .check = shown }

static const struct ws_step s_steps[] = {
	TURNS_IN("a turn with pauses", "root", NULL, slowest),
	TURNS_IN("a slow turn", "root", NULL, slow),
	TURNS_IN("a steady turn", "root", NULL, steady),
	TURNS_IN("a quick turn", "root", NULL, quick),
	TURNS_IN("a turn soon after the press", "root", NULL, soon),
	TURNS_IN("a turn as the launcher opens", "root", NULL, at_once),
	{ .what = "the launcher",
	  .event = WS_PRESS,
	  .taker = "root",
	  .layer = "launcher",
	  .front = ws_none },
	{ .what = "a tap on Settings",
	  .event = WS_TAP,
	  .at = settings_cell,
	  .layer = "launched",
	  .front = "preferences",
	  .target = "list" },
	TURNS_IN("a slow turn into Settings", "launched", "list", settings_slow),
	TURNS_IN("a steady turn into Settings", "launched", "list", settings_steady),
};

const struct ws_test ws_table = {
	.name = "launcher preview",
	.steps = s_steps,
	.nsteps = ARRAY_SIZE(s_steps),
};
