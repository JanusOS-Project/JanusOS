/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * A Gauge: a value between two others as a ring or a bar (docs/architecture/ui-format.md, "Values
 * as shapes").
 */
#ifndef GUI_LOADER_GAUGE_H
#define GUI_LOADER_GAUGE_H

#include "loader/plan.h"

#include <stdbool.h>

/* The object of a Gauge, for the page's styles and gauge_attach() */
lv_obj_t *gauge_create(lv_obj_t *parent);

/* Show the values the element is bound to. What this keeps goes with the object. False, with an
 * error that says why, for a subject it cannot show, and without memory */
bool gauge_attach(const struct page_plan *plan, const struct ui_node *node, lv_obj_t *obj);

/* Two ends of a value: the page's own, or with a subject for the upper one */
struct gauge_ends {
	int32_t min, max;
	lv_subject_t *most;
};

/* The ends an element asks for. False for a maxBind it cannot take */
bool gauge_ends(const struct page_plan *plan, const struct ui_node *node, struct gauge_ends *ends);

#endif /* GUI_LOADER_GAUGE_H */
