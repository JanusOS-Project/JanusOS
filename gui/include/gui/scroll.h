/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */
/**
 * @file
 * @brief Lists that scroll as a picture of their content.
 *
 * Drawing all the widgets of a list again for each frame takes about as long as a scan of the
 * panel. While it scrolls, a list is therefore shown from a picture of the rows in sight, in
 * which only the rows that come into sight, and what changes, are drawn. Nothing about the list
 * is different for its owner: it stays a widget that LVGL scrolls and that takes the finger.
 */
#ifndef GUI_SCROLL_H
#define GUI_SCROLL_H

#include "lvgl.h"

#include <stdbool.h>
#include <stdint.h>

/**
 * @brief Have a list that scrolls up and down do so on a picture from now on.
 *
 * A list whose look does not allow it, or for which there is no memory
 * (CONFIG_JANUS_COMPOSITOR_KB), is drawn as before: it needs a plain ground, its own or that of
 * what it lies on, with nothing between them, and it lies on the display whole.
 *
 * @param list The list. Its registration goes with it.
 * @return False if out of memory: the list is as before.
 */
bool gui_scroll_picture(lv_obj_t *list);

/**
 * @brief Tell that a finger is on a widget, which may be the start of a scroll.
 *
 * The picture of a list around it is drawn meanwhile, in steps that wait for everything else. A
 * finger that still rests may as well tap: the picture then takes only room that is free.
 *
 * @param obj   The widget, or NULL.
 * @param moves Whether the finger has begun to move up or down.
 */
void gui_scroll_touch(lv_obj_t *obj, bool moves);

/**
 * @brief Keep a list's picture though the list rests, as it is to scroll on.
 *
 * Without this it goes 120 ms after the last movement, and the next one draws all of it again. It
 * still gives way to a slide that needs its room. The last call counts, whatever its list.
 *
 * @param list The list, which need not have a picture yet, nor ever have one.
 * @param ms   For how long from now.
 */
void gui_scroll_keep(const lv_obj_t *list, uint32_t ms);

#endif /* GUI_SCROLL_H */
