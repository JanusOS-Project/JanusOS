/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Resolve UI protection, display preferences and wrist events on the GUI thread.
 */

/**
 * @file
 * @brief Display decisions for the GUI owner.
 */
#ifndef JANUS_WM_DISPLAY_H
#define JANUS_WM_DISPLAY_H

#include "power/display.h"

/** @brief Subscribe after GUI initialization, once on the GUI thread. */
void wm_display_start(void);

/**
 * @brief Light the screen for something the user has to see now, such as a phone that asks to be
 * paired.
 *
 * Nothing for a lit one. "system/screen" says when it is on. The screen then times out as after
 * any wake, unless a layer keeps it visible (struct layer). It is no gesture: the setting that
 * turns those off, and the battery saver, do not hold it back. GUI thread only.
 */
void wm_display_light(void);

/**
 * @brief Have the screen at a brightness of its own for as long as something needs it.
 *
 * It takes the place of the setting and of what the battery saver allows, and changes neither. Who
 * asks gives it back on every way out, the one of the screen going dark included. GUI thread only.
 *
 * @param percent 1 to 100, or 0 to give it back.
 */
void wm_display_override(uint8_t percent);

/**
 * @brief Tell the brightness the screen is to have now.
 *
 * For the port, on each turn of the GUI's loop: it hears of a change in no other way.
 *
 * @param wanted What "power/profile" has.
 * @return wm_display_override()'s while there is one, or else @p wanted.
 */
uint8_t wm_display_brightness(uint8_t wanted);

/**
 * @brief Tell that the watch was used: the time to the automatic dark starts again.
 *
 * For input, which the port tells of, and for a panel of the system's that has just come or gone.
 * A contact that only lies on the glass is no use (gesture_busy()), although LVGL's own
 * inactivity takes it for one, so that is not asked.
 */
void wm_display_used(void);

/**
 * @brief Tell that what is shown is being looked at, for minutes and without a touch.
 *
 * It holds back the time-out alone: an arm that goes down darkens the screen as ever, whoever is
 * watching goes on in the dark, and it holds again on a screen that is lit. With a critical battery
 * it holds back nothing. The time to the automatic dark starts at the end of it, which is no use of
 * the watch otherwise. For the destination in front, which ends it at the latest as it leaves; a
 * layer that has to be seen until it is answered has struct layer's keep_visible. GUI thread only.
 *
 * @param on Whether it is; the same again changes nothing.
 */
void wm_display_watch(bool on);

/**
 * @brief Note that the screen was lit.
 *
 * For the time-out that is a use like any other. For the wrist it is none: an arm that goes down
 * now ends the look.
 */
void wm_display_lit(void);

/**
 * @brief Tell how long the watch has not been used.
 * @return Milliseconds since wm_display_used() or wm_display_lit().
 */
uint32_t wm_display_idle(void);

/**
 * @brief Evaluate a pending display change after dispatching input.
 * @param dark Whether the panel is currently non-interactive.
 * @param interacting True for ongoing contact or a new input.
 * @param inactive_ms Time since the last input or wake, in milliseconds.
 * @param timeout_ms Automatic screen timeout, zero to disable.
 * @return One automatic display action. The port performs the device transition.
 */
enum display_action wm_display_next(bool dark, bool interacting, uint32_t inactive_ms,
				    uint32_t timeout_ms);

#endif
