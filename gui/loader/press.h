/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * How an element shows a finger on it: darker with all it holds, or smaller, by pressedScale, and
 * springing back (docs/architecture/ui-format.md). One that covers more than half of the display
 * as the finger goes down is a page or its ground, on which any change would flash: it shows
 * nothing.
 */
#ifndef GUI_LOADER_PRESS_H
#define GUI_LOADER_PRESS_H

#include "lvgl.h"

#include <stdbool.h>

/* Darken an object while it is pressed. False without memory. */
bool press_darken(lv_obj_t *obj);

/* Not after all, as it has a look of its own for that. Nothing for an object never told to */
void press_plain(lv_obj_t *obj);

/*
 * Draw an object at so many percent of its size while it is pressed. One that has nothing to show
 * its size by at a bearable price is darkened instead. What this keeps goes with the object. False
 * without memory.
 */
bool press_shrink(lv_obj_t *obj, int32_t percent);

#endif /* GUI_LOADER_PRESS_H */
