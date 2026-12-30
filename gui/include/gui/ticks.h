/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief The pulses felt as something on the screen passes its marks.
 *
 * What the crown or a finger moves has marks: the options of a wheel, every so many px of a list.
 * A pulse belongs to the moment the picture passes one, not to the input that will take it there,
 * and has to be asked for a little earlier, as a motor takes time to start. Where the marks pass
 * faster than the motor can tell them apart, every second, third or later one is felt, evenly.
 *
 * The pulses go to the haptics service (docs/architecture/input.md), which nobody waits for. On the
 * gui thread. The state is the owner's; all 0 is before anything has moved.
 */
#ifndef GUI_TICKS_H
#define GUI_TICKS_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** The marks of one thing that moves. */
struct gui_ticks {
	/** The mark it is at. */
	int32_t mark;
	/** When the last pulse was asked for, in ms, if one ever was. */
	uint32_t pulsed;
	bool felt;
	/** The end it has been felt to run into, -1 or 1; 0 for none. */
	int8_t end;
};

/**
 * @brief Begin at a mark, silently: something else has the thing now, or has put it there.
 *
 * @param t    The marks.
 * @param mark The one it is at.
 */
void gui_ticks_start(struct gui_ticks *t, int32_t mark);

/**
 * @brief Tell where it will be in CONFIG_JANUS_GUI_TICK_LEAD_MS; at each frame of a motion.
 *
 * @param t    The marks.
 * @param mark The mark it will be at. One other than the last is felt, if its turn has come;
 *             several passed at once are one pulse.
 * @param now  The time, osal_time_ms().
 */
void gui_ticks_pass(struct gui_ticks *t, int32_t mark, uint32_t now);

/**
 * @brief It has run into an end: felt once, until it passes a mark again.
 *
 * @param t   The marks.
 * @param end Which end, -1 or 1.
 * @param now The time.
 */
void gui_ticks_end(struct gui_ticks *t, int end, uint32_t now);

#ifdef __cplusplus
}
#endif

#endif /* GUI_TICKS_H */
