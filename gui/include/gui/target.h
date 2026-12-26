/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief Targets: what takes a tap, and the ground around it, from which the nearest one gets it.
 *
 * A fingertip covers some 8 mm and lands a few px beside what its owner looks at. A press on the
 * ground is therefore told to LVGL as one on the nearest target within
 * CONFIG_JANUS_TARGET_REACH_PX, which shows it at once. One on a target is that target's, however
 * near the next one is, and one on a widget that is neither stays where it is. The page loader says
 * for every element what it is. A widget built in C that takes taps says so itself if it is small.
 *
 * What the finger is on or nearest to decides. So what shows and is no target, such as a page's
 * title, a clock or an entry that only tells something, keeps a press on it, and one nearer to it
 * than to the nearest target. Two things keep none from a target: what the target lies on, and what
 * is so close beside or below it that its middle is in reach, such as the colon between two wheels
 * or the name under a symbol. A text above a target is a heading and does keep it.
 *
 * All of it on the gui thread.
 */
#ifndef GUI_TARGET_H
#define GUI_TARGET_H

#include "lvgl.h"

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Say what an object is for a finger. Without this call it is neither.
 *
 * @param obj   The object.
 * @param takes Whether it takes taps. If not it is ground: a tap on it is for what is next to it.
 *              A target as large as the display is ground as well for the smaller ones on it, and
 *              takes what is near none of them, or is kept from them.
 */
void gui_target_set(lv_obj_t *obj, bool takes);

/**
 * @brief Tell whether an object is a target.
 *
 * @param obj The object.
 * @return Whether gui_target_set() has said that it takes taps.
 */
bool gui_target_is(const lv_obj_t *obj);

/**
 * @brief Say that an object follows a finger itself, as a slider does.
 *
 * A drag that way with the finger on it is the object's: no gesture of a layer (gui/gesture.h) is
 * asked for it. One from an edge is still the layer's that waits for one there, before the object
 * hears of the finger.
 *
 * @param obj The object.
 * @param way #LV_DIR_HOR, #LV_DIR_VER or both; #LV_DIR_NONE for no way any more.
 */
void gui_target_follows(lv_obj_t *obj, lv_dir_t way);

/** A target as the finger finds it. */
struct gui_target {
	lv_obj_t *obj;
	/** What shows of it, its parents' edges taken off. */
	lv_area_t shown;
	/** Whether all of it shows. */
	bool whole;
	/**
	 * How far a press gets it straight across and straight down through the middle of what
	 * shows, in px: more than its width and height, but for a near neighbor's half.
	 */
	int32_t across, down;
	/** Points within what shows, of a grid 4 px wide, that get what is no target. */
	uint32_t lost;
};

/**
 * @brief Tell of every target that shows on a display, for tests and tools.
 *
 * @param disp  The display.
 * @param each  Called once for each target, but for one as large as the display.
 * @param user  Given to it.
 */
void gui_target_each(lv_display_t *disp, void (*each)(const struct gui_target *t, void *user),
		     void *user);

#ifdef __cplusplus
}
#endif

#endif /* GUI_TARGET_H */
