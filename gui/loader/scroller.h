/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief How the content of an element that scrolls moves under the crown and past its ends.
 *
 * Every element that scrolls by design has one scroller, whatever page it is in. Within the content
 * a finger's scroll is LVGL's. The scroller does the rest: a turn of the crown, the way past an end
 * and back, the same for both, and the pulses of a crown target. gui/crown.h chooses the target.
 */
#ifndef GUI_LOADER_SCROLLER_H
#define GUI_LOADER_SCROLLER_H

#include "loader/source/ui.h"
#include "lvgl.h"

#include <stdbool.h>
#include <stdint.h>

/** Past an end the content goes no farther than what shows of it divided by this. */
#define SCROLLER_STRETCH 3

/**
 * @brief Whether an element scrolls by design, and not only because LVGL lets every object.
 *
 * That is a Scroll or a List, and any other element that says so with scrollable="true". With
 * scrollable="false" only a crown target does, by the crown alone.
 *
 * @param node The element.
 */
bool scroller_by_design(const struct ui_node *node);

/**
 * @brief Give an object its scroller, before anything else that listens to its LV_EVENT_SCROLL.
 *
 * It listens first so that the others see the content where it ends up. It goes with the object. An
 * object that has one keeps it.
 *
 * @param obj  What was built for the element.
 * @param node The element.
 * @return False if out of memory: the object has none.
 */
bool scroller_attach(lv_obj_t *obj, const struct ui_node *node);

/** @brief How the crown moves a target, as its attributes say (docs/architecture/input.md). */
struct scroller_turns {
	/** crownStep: px a detent. Of an item snap, only for the way past an end. */
	int32_t step;
	/** crownHapticEvery: the detents, or the children of an item snap, to a pulse; 0 for
	 * none. */
	int32_t every;
	/** crownSnap="item": a detent is a child, and a turn ends with one at the start. */
	bool snap;
};

/**
 * @brief Make the content one the crown moves, which is then felt under a finger, too.
 *
 * @param obj   An object with a scroller.
 * @param turns How.
 */
void scroller_set_turns(lv_obj_t *obj, const struct scroller_turns *turns);

/**
 * @brief The crown turned.
 *
 * The content follows at the pace of the turn (gui/follow.h). A turn past an end holds it there,
 * and it comes back once the turn is over. While a finger drags the content a turn does nothing.
 *
 * @param obj    An object with a scroller; nothing happens for one without.
 * @param phases Contacts, a quarter of a detent each, positive towards the end of the content.
 */
void scroller_turn(lv_obj_t *obj, int phases);

/**
 * @brief How far the content can go from its start, along the way it scrolls.
 *
 * @param obj    The object.
 * @param across Its content runs across, not down.
 * @return px, 0 for content that fits.
 */
int32_t scroller_limit(const lv_obj_t *obj, bool across);

/**
 * @brief Where the content is, from its start.
 *
 * @param obj    The object.
 * @param across Its content runs across, not down.
 * @return px; below 0 or above scroller_limit() past an end.
 */
int32_t scroller_position(const lv_obj_t *obj, bool across);

#endif /* GUI_LOADER_SCROLLER_H */
