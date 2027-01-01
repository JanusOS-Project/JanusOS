/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief The crown targets of a page built by the loader: which one the crown turns, and
 * turning it.
 *
 * Everything here runs on the gui thread, the only thread that calls LVGL.
 */
#ifndef GUI_CROWN_H
#define GUI_CROWN_H

#include "lvgl.h"

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/** How long a Scroll takes at most to come to rest after a turn that came at once, in ms, whatever
 * the distance, the way past an end and back with it. After a slow turn it may take 0.3 s more. */
#define CROWN_SCROLL_MS 750

/**
 * @brief The crown target a turn would move in a page: the one that has the focused state.
 *
 * A page declares its targets with crown="true" on a Scroll, a Picker or a Slider. One is active:
 * the default (crownDefault="true", or the only target) until a touch selects another. As in
 * gui_crown_turn(), a hidden active target gives way to the default when that is visible.
 *
 * This only reports. It changes neither which target is active nor which has the focused
 * state: a hidden active target stays the active one until gui_crown_turn() moves the default
 * in its place, which is what makes the change.
 *
 * @param page The root of a tree the loader built, still alive.
 * @return The target a turn would move now, or NULL when the page has no crown target, was not
 * built by the loader, or has no target visible.
 */
lv_obj_t *gui_crown_active(lv_obj_t *page);

/**
 * @brief Turn the crown target in use in a page.
 *
 * The target is the page's active one, as gui_crown_active() says. A hidden active target
 * gives way to the page's default target when that is visible, which then becomes the one
 * in use.
 *
 * steps and phases describe one turn at two resolutions, as struct wm_input has them: steps
 * counts the turn in whole detents, phases in quarter detents of the same motion, and the two
 * have the same sign. They are not added: a crown without a phase axis sends four phases per
 * detent, so one detent of it comes as steps = 1 and phases = 4.
 *
 * Every kind of target moves by phases alone; steps plays no part.
 *
 * A Scroll goes toward the end of its content for positive values. Four phases are its step
 * (crownStep, 56 px by default), or with crownSnap="item" the way to the next child, and the child
 * nearest to the start of the viewport goes there once the turn is over. The content follows at the
 * pace of the turn, and a fraction of a pixel is kept for the next one. Past an end the content
 * goes on, ever less, and comes back once the turn is over; with elastic="false" it stays within
 * its ends.
 *
 * Of a Picker the options go by, slowly turned one for each CONFIG_JANUS_GUI_WHEEL_PHASES phases,
 * and each that comes to the middle sends one LV_EVENT_VALUE_CHANGED (docs/architecture/input.md).
 * At the end of a range no event is sent.
 *
 * The value of a Slider goes up for positive ones, four of them its step, and to a whole step once
 * the turn is over. While a finger is on it a turn does nothing.
 *
 * A finger that scrolls a Scroll ends its motion and has it until it lifts: a turn does nothing
 * then. A programmatic scroll ends no motion, and selects no target.
 *
 * @param page The root of a tree the loader built, still alive.
 * @param steps Whole detents of the turn, positive toward the end of the content or the last
 * option. Nothing here goes by them.
 * @param phases Quarter detents of the same turn, with the sign of the direction turned; four
 * per detent.
 * @return True when a target took the turn, even where it had nowhere to go; false for a page
 * without a crown target, a tree the loader did not build, or no target visible.
 */
bool gui_crown_turn(lv_obj_t *page, int steps, int phases);

#ifdef __cplusplus
}
#endif

#endif /* GUI_CROWN_H */
