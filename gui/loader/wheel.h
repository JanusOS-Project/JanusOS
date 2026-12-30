/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * How the options of a Picker move, under the crown and a finger (docs/architecture/input.md).
 */
#ifndef GUI_LOADER_WHEEL_H
#define GUI_LOADER_WHEEL_H

#include "loader/source/ui.h"
#include "lvgl.h"

#include <stdbool.h>
#include <stdint.h>

/**
 * @brief Take over the motion of a Picker's options from its roller.
 *
 * The roller keeps the options, the one selected and their look. From here on nothing else selects
 * one: use wheel_show(). What this keeps goes with the object. Call it before anything that listens
 * for the object's LV_EVENT_RELEASED or LV_EVENT_VALUE_CHANGED: the roller's own of a lift, which
 * has an option of its own choice, is kept from them.
 *
 * @param obj  The Picker's roller, new.
 * @param node The Picker.
 * @return False without memory, which fails the build.
 */
bool wheel_attach(lv_obj_t *obj, const struct ui_node *node);

/**
 * @brief Show an option at rest, at once and without an event.
 *
 * A motion under way ends. Also to be called after the options have been made again.
 *
 * @param obj    The Picker.
 * @param option Its index.
 */
void wheel_show(lv_obj_t *obj, uint32_t option);

/**
 * @brief Tell whether the user moves the options: a finger, or what it or the crown has begun.
 *
 * @param obj The Picker.
 * @return True until they are at rest.
 */
bool wheel_moving(lv_obj_t *obj);

/**
 * @brief Tell whether the finger on the options has moved them, or did until it let go.
 *
 * @param obj The Picker.
 * @return False for a finger that has only wobbled, which taps.
 */
bool wheel_dragged(lv_obj_t *obj);

/**
 * @brief The crown turns the options.
 *
 * Each option that comes to the middle is told by one LV_EVENT_VALUE_CHANGED, several in a frame
 * by one, and felt as it does.
 *
 * @param obj    The Picker.
 * @param phases How far, in quarter detents, signed.
 */
void wheel_turn(lv_obj_t *obj, int phases);

#endif /* GUI_LOADER_WHEEL_H */
