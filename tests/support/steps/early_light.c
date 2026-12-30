// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The watch test of the panel's power before the light, docs/architecture/power-management.md,
 * "Power before the light", for the development RAM image of the HK10 Pro Max+ only
 * (-DJANUS_TEST_RAM_STEPS=early_light), as steps of the watch step runner (watch_steps.h). It
 * publishes what the health service would: turns of the wrist that come to nothing, after each of
 * which the dark panel must have had power and lose it again; one whose end never comes; and raises
 * with a turn before them and without one, whose times to the first frame it notes. Each of these
 * ends with the arm that is put back. That must not end a look at a watch that was used.
 */
#include "../watch_steps.h"

#include "datacenter/datacenter.h"
#include "datacenter/topics/health.h"
#include "datacenter/topics/system.h"
#include "gui/gui.h"
#include "osal/time.h"
#include "wm/display.h"

#include <zephyr/device.h>
#include <zephyr/pm/device.h>
#include <zephyr/sys/printk.h>
#include <zephyr/sys/util.h>
#include <errno.h>
#include <stdint.h>

#define TURNS  100
#define RAISES 10
/* The longest the panel may take to get its power or to lose it, and a raise to its frame */
#define LONGEST_MS 1000
/* How long before a raise its turn is seen, at least */
#define AHEAD_MS 300
/* The longest a turn without an end keeps the panel's power (wm/display/wrist.h), and more */
#define EXPIRES_MS 2500
#define DARK_MS	   (CONFIG_JANUS_SCREEN_IDLE_MS + 3000)

static struct {
	unsigned stage, done;
	uint32_t at; /* when the stage began */
	uint32_t most; /* the longest wait */
	uint32_t took[RAISES];
	volatile bool drawn;
} s;

static bool lit(void)
{
	struct dc_system_screen screen;

	return dc_read(&dc_system_screen, &screen, sizeof(screen)) == DC_OK &&
	       screen.state == DC_SCREEN_ON;
}

static bool powered(void)
{
	enum pm_device_state state;

	return pm_device_state_get(DEVICE_DT_GET(DT_CHOSEN(zephyr_display)), &state) == 0 &&
	       state == PM_DEVICE_STATE_ACTIVE;
}

static void next(unsigned stage)
{
	s.stage = stage;
	s.at = osal_time_ms();
}

static int ended(int rc)
{
	next(0);
	return rc;
}

static int turn(bool over)
{
	const struct dc_health_turn event = { .at_ms = osal_time_ms(), .over = over };

	return dc_publish(&dc_health_turn, &event, sizeof(event)) == DC_OK ? 0 : -EIO;
}

/* A turn, the power, its end and the power gone, TURNS times */
static int turns(void)
{
	uint32_t waited = osal_time_ms() - s.at;

	if (lit() || (s.stage && waited > LONGEST_MS))
		return ended(-ETIMEDOUT);
	switch (s.stage) {
	case 0:
		if (s.done == TURNS)
			return ended(0);
		next(1);
		return turn(false) ? ended(-EIO) : 1;
	case 1:
		if (!powered())
			return 1;
		s.most = MAX(s.most, waited);
		next(2);
		return turn(true) ? ended(-EIO) : 1;
	default:
		if (powered())
			return 1;
		s.done++;
		s.stage = 0;
		return 1;
	}
}

static bool turned(char *note, size_t size)
{
	snprintk(note, size, "%u turns, power within %u ms", s.done, s.most);
	return s.done == TURNS;
}

/* A turn whose end never comes */
static int forgotten(void)
{
	uint32_t waited = osal_time_ms() - s.at;

	if (lit() || (s.stage && waited > EXPIRES_MS))
		return ended(-ETIMEDOUT);
	if (s.stage == 0) {
		next(1);
		return turn(false) ? ended(-EIO) : 1;
	}
	if (s.stage == 1) {
		if (powered())
			s.stage = 2;
		return 1;
	}
	if (powered())
		return 1;
	s.most = waited;
	return ended(0);
}

static bool expired(char *note, size_t size)
{
	snprintk(note, size, "power gone after %u ms", s.most);
	return !powered();
}

static void drawn(void *user)
{
	ARG_UNUSED(user);
	s.took[s.done] = osal_time_ms() - s.at;
	s.drawn = true;
}

/* A raise, its first frame, and the arm down again, RAISES times */
static int raises(bool ahead)
{
	uint32_t now = osal_time_ms(), waited = now - s.at;
	const struct dc_health_raise up = { .at_ms = now };
	/* The arm began to go down before the screen was lit */
	const struct dc_health_lower down = { .since_ms = s.at, .at_ms = now, .put_back = 1 };

	if (waited > LONGEST_MS && s.stage)
		return ended(-ETIMEDOUT);
	switch (s.stage) {
	case 0:
		next(1);
		return ahead && turn(false) ? ended(-EIO) : 1;
	case 1:
		if (waited < AHEAD_MS)
			return 1;
		if (powered() != ahead)
			return ended(-EIO);
		s.drawn = false;
		next(2);
		return dc_publish(&dc_health_raise, &up, sizeof(up)) == DC_OK ? 1 : ended(-EIO);
	case 2:
		if (!lit())
			return 1;
		s.stage = 3;
		gui_after_frame(drawn, NULL);
		return 1;
	case 3:
		if (!s.drawn)
			return 1;
		next(4);
		return dc_publish(&dc_health_lower, &down, sizeof(down)) == DC_OK ? 1 : ended(-EIO);
	default:
		if (lit() || powered())
			return 1;
		s.stage = 0;
		return ++s.done == RAISES ? ended(0) : 1;
	}
}

/* A look at a watch that is used: a hand put back does not end it, an arm that hangs does */
static int used(void)
{
	uint32_t now = osal_time_ms(), waited = now - s.at;
	const struct dc_health_raise up = { .at_ms = now };
	const struct dc_health_lower down = { .since_ms = now - 100,
					      .at_ms = now,
					      .put_back = s.stage == 2 };

	if (waited > LONGEST_MS && s.stage)
		return ended(-ETIMEDOUT);
	switch (s.stage) {
	case 0:
		next(1);
		return dc_publish(&dc_health_raise, &up, sizeof(up)) == DC_OK ? 1 : ended(-EIO);
	case 1:
		if (!lit())
			return 1;
		wm_display_used();
		next(2);
		return 1;
	case 2:
	case 3:
		if (waited < AHEAD_MS)
			return 1;
		if (!lit())
			return ended(-EIO);
		next(s.stage + 1);
		return dc_publish(&dc_health_lower, &down, sizeof(down)) == DC_OK ? 1 : ended(-EIO);
	default:
		return lit() || powered() ? 1 : ended(0);
	}
}

static bool ended_dark(char *note, size_t size)
{
	ARG_UNUSED(note);
	ARG_UNUSED(size);
	return !powered();
}

static int raises_ahead(void)
{
	return raises(true);
}

static int raises_alone(void)
{
	return raises(false);
}

/* Their times, and a new count for the next step */
static bool raised(char *note, size_t size)
{
	unsigned done = s.done;
	size_t len = snprintk(note, size, "ms");

	for (unsigned i = 0; i < done && len < size; i++)
		len += snprintk(note + len, size - len, " %u", s.took[i]);
	s.done = 0;
	return done == RAISES;
}

static bool counted(char *note, size_t size)
{
	bool ok = turned(note, size);

	s.done = 0;
	return ok;
}

/* The face behind a dark panel */
#define DARK(what_, event_, ms_) \
	.what = (what_), .event = (event_), .layer = "root", .panel = WS_DARK, .settle_ms = (ms_)

#define DO(what_, ms_, action_, check_) \
	{ DARK(what_, WS_ACTION, ms_), .action = (action_), .check = (check_) }

#define TURNS_MS  (LONGEST_MS * TURNS)
#define RAISES_MS (LONGEST_MS * RAISES * 4)

static const struct ws_step s_steps[] = {
	{ DARK("1 dark", WS_NOTHING, DARK_MS) },
	DO("2 turns to nothing", TURNS_MS, turns, counted),
	DO("3 turn without end", EXPIRES_MS + LONGEST_MS, forgotten, expired),
	DO("4 raises after turns", RAISES_MS, raises_ahead, raised),
	DO("5 raises alone", RAISES_MS, raises_alone, raised),
	DO("6 put back after a use", LONGEST_MS * 4, used, ended_dark),
	{ .what = "7 press wakes", .event = WS_PRESS, .layer = "root", .panel = WS_LIT_AGAIN },
};

const struct ws_test ws_table = {
	.name = "early light test",
	.steps = s_steps,
	.nsteps = ARRAY_SIZE(s_steps),
};
