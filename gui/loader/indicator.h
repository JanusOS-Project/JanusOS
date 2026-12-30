/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief The scroll indicator, the same for every element that scrolls by design.
 *
 * It shows where the content is while it moves (docs/architecture/ui-format.md, "The scroll
 * indicator"). A page writes nothing for it.
 */
#ifndef GUI_LOADER_INDICATOR_H
#define GUI_LOADER_INDICATOR_H

#include "lvgl.h"

#include <stdbool.h>

/** An element, loader/source/ui.h. */
struct ui_node;

/**
 * @brief Give an element its scroll indicator, unless it says scrollbar="off".
 *
 * It goes with the object. An object that has one keeps it, or loses it to an "off".
 *
 * @param obj  What was built for an element that scrolls by design (loader/scroller.h).
 * @param node The element.
 * @param page What the page is built from: of the indicators one page opens with the first shows.
 * @return False if out of memory, which fails the build of the element as other missing memory
 * does.
 */
bool indicator_attach(lv_obj_t *obj, const struct ui_node *node, const void *page);

/** @brief What an indicator shows now. */
struct indicator_view {
	/** LV_OPA_TRANSP for nothing, LV_OPA_COVER for all of it, between them as it fades. */
	lv_opa_t level;
	/** Where the track is, and the thumb on it, on the display. */
	lv_area_t track, thumb;
};

/**
 * @brief Look at an object's indicator, for a test.
 *
 * @param obj  The object.
 * @param view Filled in.
 * @return False for one that has none, or that has nothing to show as its content fits.
 */
bool indicator_look(lv_obj_t *obj, struct indicator_view *view);

#endif /* GUI_LOADER_INDICATOR_H */
