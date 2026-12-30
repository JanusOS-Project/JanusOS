// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The GUI clock of the JanusOS QEMU image, for frames inside an animation that are the same in
 * every run. All times are in milliseconds.
 *
 * LVGL's tick comes from here. It follows the kernel's uptime until a script holds it, less
 * the time it was held before, so every test that never holds it sees the clock it always
 * had. Everything that runs on the tick stops with it: LVGL's timers and animations, the
 * launcher's motion and the GUI loop's frame budget. What keeps the kernel's time goes on
 * while it is held: the services, the resource worker, a staging retry after a failed work
 * allocation (stage_delay()) and the display policy's timeouts (wm/display/display.c).
 *
 * A step advances a held clock by one millisecond per GUI loop turn, so the gui_step() of each
 * turn runs the timers due at that value, as in real time, and never two values at once.
 * Before each millisecond the GUI thread waits for the resource worker to finish the work it
 * was given, so a page or a glyph arrives at the same clock value in every run.
 *
 * While the clock is held and not stepping, the GUI thread only reads the bridge's lines and
 * runs their commands (sim_clock_held(), mps2.c's poll_screen()): deferred work, service
 * deliveries and drawing wait for the next step. A hold also restarts every LVGL timer's period
 * from the held value. What follows a hold then depends on the commands and not on how many
 * loop turns their UART bytes took, nor on where the timers' periods stood when it came.
 *
 * The touch points carry the kernel's uptime (screen/pointer.c), which is LVGL's tick on the
 * watch but not here once the clock was held. They are read through this clock, which turns
 * their time into the tick. LVGL and the gestures subtract one from the other: a point left in
 * uptime is ahead of the tick, and the press it starts counts as a hold at once.
 */
#include "clock.h"

#include "sim_cmd.h"

#include "gui/gui.h"
#include "gui/preload.h"
#include "lvgl.h"
#include "osal/osal.h"

#include <stdio.h>
#include <string.h>

/* The longest step, and how long a step waits for the worker, in the kernel's uptime */
#define STEP_MAX_MS   10000u
#define SETTLE_MAX_MS 3000u

enum mode {
	RUNNING,
	HELD,
	STEPPING
};

static const char *const mode_names[] = {
	[RUNNING] = "running",
	[HELD] = "held",
	[STEPPING] = "stepping",
};

/* GUI thread only, as are LVGL's calls of sim_clock_ms() */
static enum mode mode;
/* The tick while held or stepping, and the value a step stops at */
static uint32_t held, target;
/* The tick at the last hold, for the query; whether there was one */
static uint32_t hold_at;
static bool ever_held;
/* The step's length, as the command gave it */
static uint32_t length;
/* Uptime spent held before the last "run", subtracted from the uptime */
static uint32_t lost;
/* The pointer's own read callback */
static lv_indev_read_cb_t read_pointer;

uint32_t sim_clock_ms(void)
{
	return mode == RUNNING ? osal_time_ms() - lost : held;
}

void sim_clock_start(void)
{
	lv_tick_set_cb(sim_clock_ms);
}

/* The tick at uptime t, which has passed. The clock went on from the held value at the last "run":
 * what came before that, or comes while it is held, counts as at that value. */
static uint32_t tick_at(uint32_t t)
{
	uint32_t now = osal_time_ms();

	if (mode != RUNNING || now - t > now - lost - held)
		return held;
	return t - lost;
}

static void read_in_ticks(lv_indev_t *indev, lv_indev_data_t *data)
{
	read_pointer(indev, data);
	data->timestamp = tick_at(data->timestamp);
}

void sim_clock_pointer(void)
{
	lv_indev_t *indev = lv_indev_get_next(NULL);

	while (indev && lv_indev_get_type(indev) != LV_INDEV_TYPE_POINTER)
		indev = lv_indev_get_next(indev);
	if (!indev)
		return;
	read_pointer = lv_indev_get_read_cb(indev);
	lv_indev_set_read_cb(indev, read_in_ticks);
}

bool sim_clock_held(void)
{
	return mode == HELD;
}

/* Block the GUI thread until the worker has done its work, at most SETTLE_MAX_MS of uptime,
 * checking each millisecond. */
static bool settle(void)
{
	uint32_t start = osal_time_ms();

	while (!gui_preload_settled()) {
		if (osal_time_ms() - start >= SETTLE_MAX_MS)
			return false;
		osal_wdog_feed();
		osal_sleep_ms(1);
	}
	return true;
}

void sim_clock_poll(void)
{
	if (mode != STEPPING)
		return;
	if (held != target) {
		if (!settle()) {
			mode = HELD;
			sim_echo("clock: staging did not settle\n");
			return;
		}
		held++;
		/* The loop must not sleep: the next millisecond is the next turn */
		gui_wake();
		return;
	}
	/* The gui_step() after the last advance ran the timers due at the target. Draw what they
	 * invalidated: the flush returns once the bridge has the frame. */
	lv_refr_now(NULL);
	mode = HELD;
	sim_echo("clock stepped %u\n", (unsigned int)length);
}

/* A decimal number of 1 to STEP_MAX_MS and nothing else, or 0 */
static uint32_t parse_ms(const char *s)
{
	uint32_t ms = 0;

	if (*s == '\0')
		return 0;
	for (; *s; s++) {
		if (*s < '0' || *s > '9')
			return 0;
		ms = ms * 10u + (uint32_t)(*s - '0');
		if (ms > STEP_MAX_MS)
			return 0;
	}
	return ms;
}

/* True if the clock is in the mode the verb needs; otherwise says so */
static bool allowed(const char *verb, enum mode need)
{
	if (mode == need)
		return true;
	sim_echo_error("clock: cannot %s while %s\n", verb, mode_names[mode]);
	return false;
}

/* Restart every LVGL timer's period from the tick, the held value: a timer created before the
 * hold runs next a whole period after it, whatever its phase was. */
static void restart_timers(void)
{
	for (lv_timer_t *t = lv_timer_get_next(NULL); t; t = lv_timer_get_next(t))
		lv_timer_reset(t);
}

/* "x clock" alone: the clock's time since the last hold, a stepping clock as held */
static void report(void)
{
	if (!ever_held)
		sim_echo("clock running\n");
	else
		sim_echo("clock %s at %u\n", mode == RUNNING ? "running" : "held",
			 (unsigned int)(sim_clock_ms() - hold_at));
}

bool sim_clock_cmd(const char *args)
{
	char verb[8] = "";
	const char *rest;
	int n = 0;

	if (sscanf(args, "%7s %n", verb, &n) < 1) {
		report();
		return true;
	}
	rest = args + n;
	if (strcmp(verb, "hold") && strcmp(verb, "step") && strcmp(verb, "redraw") &&
	    strcmp(verb, "run"))
		return false;
	if (!allowed(verb, strcmp(verb, "hold") ? HELD : RUNNING))
		return true;
	if (!strcmp(verb, "step")) {
		uint32_t ms = parse_ms(rest);

		if (!ms) {
			sim_echo_error("clock: bad arguments\n");
			return true;
		}
		length = ms;
		target = held + ms;
		mode = STEPPING;
		/* sim_clock_poll() advances the first millisecond in this turn */
		return true;
	}
	if (*rest) {
		sim_echo_error("clock: bad arguments\n");
		return true;
	}
	if (!strcmp(verb, "hold")) {
		held = sim_clock_ms();
		hold_at = held;
		ever_held = true;
		mode = HELD;
		/* lv_timer_reset() takes the tick, now the held value */
		restart_timers();
		sim_echo("clock held\n");
	} else if (!strcmp(verb, "redraw")) {
		lv_obj_invalidate(lv_screen_active());
		lv_refr_now(NULL);
		sim_echo("clock redrawn\n");
	} else {
		/* Go on from the held value: the time spent held does not count */
		lost = osal_time_ms() - held;
		mode = RUNNING;
		sim_echo("clock running\n");
	}
	return true;
}
