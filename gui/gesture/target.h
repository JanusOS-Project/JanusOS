/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief Where a press goes, for the gesture (gui/target.h).
 */
#ifndef GUI_GESTURE_TARGET_H
#define GUI_GESTURE_TARGET_H

#include "lvgl.h"

/** @brief What LVGL finds at a point of the display, or NULL. */
lv_obj_t *target_at(lv_display_t *disp, lv_point_t at);

/** @brief Whether an object follows a finger along a way itself (gui_target_follows()). */
bool target_follows(lv_obj_t *obj, lv_dir_t way);

/** @brief Where to tell LVGL of a press at a point: there, or on the nearest target. */
lv_point_t target_for(lv_display_t *disp, lv_point_t at);

#endif /* GUI_GESTURE_TARGET_H */
