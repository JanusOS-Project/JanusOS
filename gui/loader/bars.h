/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Bars: a series as columns side by side (docs/architecture/ui-format.md, "Values as shapes").
 */
#ifndef GUI_LOADER_BARS_H
#define GUI_LOADER_BARS_H

#include "loader/plan.h"

#include <stdbool.h>

/* The object of a Bars, for the page's styles and bars_attach() */
lv_obj_t *bars_create(lv_obj_t *parent);

/* Show the series the element is bound to. What this keeps goes with the object. False, with an
 * error that says why, for a subject it cannot show, and without memory */
bool bars_attach(const struct page_plan *plan, const struct ui_node *node, lv_obj_t *obj);

#endif /* GUI_LOADER_BARS_H */
