/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * A Slider: a bar whose value a finger and the crown set (docs/architecture/ui-format.md, "Values
 * as shapes").
 */
#ifndef GUI_LOADER_SLIDER_H
#define GUI_LOADER_SLIDER_H

#include "loader/plan.h"

#include <stdbool.h>
#include <stdint.h>

/* The object of a Slider, for the page's styles and slider_attach() */
lv_obj_t *slider_create(lv_obj_t *parent);

/*
 * Have the object show the value the element is bound to, and a finger and slider_turn() move it.
 * It tells of a value they have set with LV_EVENT_VALUE_CHANGED, as often as an onChange may come,
 * and as it is deleted of one it had yet to tell. So call this before anything that listens. What
 * it keeps goes with the object. False, with an error that says why, for a subject it cannot show,
 * and without memory.
 */
bool slider_attach(const struct page_plan *plan, const struct ui_node *node, lv_obj_t *obj);

/*
 * The crown turns the value by contacts, a quarter of the element's step each. Nothing while a
 * finger is on it. Whoever hears of the new value may delete the object.
 */
void slider_turn(lv_obj_t *obj, int phases);

/* The value a Slider shows, as its onChange carries it. False for any other object */
bool slider_value(lv_obj_t *obj, int32_t *value);

#endif /* GUI_LOADER_SLIDER_H */
