/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The GUI clock of the JanusOS QEMU image: LVGL's tick, which a script can hold, step and let
 * run again ("x clock ...", docs/development/testing.md).
 */
#ifndef JANUS_SIM_CLOCK_H
#define JANUS_SIM_CLOCK_H

#include <stdbool.h>
#include <stdint.h>

/*
 * LVGL's tick in ms: the kernel's uptime less the time spent held, wrapping as a uint32_t, or
 * the held value while the clock is held.
 */
uint32_t sim_clock_ms(void);

/* GUI thread, before the screen is created: make sim_clock_ms() LVGL's tick. */
void sim_clock_start(void);

/* GUI thread, once the screen is created, before the UI: the touch points' time in that tick. */
void sim_clock_pointer(void);

/*
 * True while the clock is held and not stepping. Until a command steps or runs it again, the GUI
 * thread is to read the bridge's lines and run their commands and do nothing else.
 */
bool sim_clock_held(void);

/* GUI thread, once each GUI loop turn before gui_step(): advance a step in progress. */
void sim_clock_poll(void);

/*
 * GUI thread: "hold", "step MS", "redraw" or "run", the arguments of the "clock" command, or
 * nothing for the time since the last hold. False for any other verb.
 */
bool sim_clock_cmd(const char *args);

#endif
