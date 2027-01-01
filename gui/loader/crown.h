/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief The crown targets of a tree while the loader builds it.
 *
 * Once the tree is live, gui/crown.h turns them.
 */
#ifndef GUI_LOADER_CROWN_H
#define GUI_LOADER_CROWN_H

#include "loader/source/ui.h"
#include "lvgl.h"

#include <stdbool.h>

/** The crown targets of one tree, from its first until the tree goes; private to crown.c */
struct crown_state;

/**
 * @brief Whether an element declares a crown target: crown="true".
 * @param node The element.
 * @return True for a target, which is a Scroll, a Picker or a Slider.
 */
bool crown_declared(const struct ui_node *node);

/**
 * @brief Note an element built for a tree as one of its crown targets.
 *
 * Called once the element is built and its properties applied. The first target of a tree
 * makes the state, which the root owns from then on: the root's LV_EVENT_DELETE frees it, so a
 * cancelled build and a deleted tree need nothing else.
 *
 * @param state The tree's state, NULL until its first target; set by this call.
 * @param node The element, with crown="true".
 * @param obj What was built for node.
 * @param root The root of the tree, which may be obj itself.
 * @return True, or false when a callback or the state could not be allocated: nothing is
 * registered then, and the state is left as it was.
 */
bool crown_register(struct crown_state **state, const struct ui_node *node, lv_obj_t *obj,
		    lv_obj_t *root);

/**
 * @brief Complete the targets of a whole tree: its default becomes the one in use, with the
 * focused state.
 *
 * The only target is the default; of several, the one with crownDefault="true", which the
 * reader makes sure there is exactly one of.
 *
 * @param state The tree's state; nothing happens for NULL.
 */
void crown_finish(struct crown_state *state);

#endif /* GUI_LOADER_CROWN_H */
