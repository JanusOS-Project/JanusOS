/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * A part of a whole, drawn by one object itself: the arc of a ring or the filled end of a bar, on a
 * track. A Gauge (loader/gauge.h) and a Slider (loader/slider.h) are one, and differ in who moves
 * it (docs/architecture/ui-format.md, "Values as shapes").
 */
#ifndef GUI_LOADER_SHAPE_H
#define GUI_LOADER_SHAPE_H

#include "loader/source/ui.h"
#include "lvgl.h"

#include <stdbool.h>
#include <stdint.h>

/* All of it. A part is from 0 to this */
#define SHAPE_WHOLE 65536

struct shape {
	lv_obj_t *obj;
	/* A ring round the content of the object, filled from the top, or else a bar, filled from
	 * the left, or from the bottom up */
	bool ring, up;
	/* The width of a ring's line */
	int32_t thickness;
	/* What is filled, and what is not, if that has a color */
	lv_color_t color, track;
	bool tracked;
	/* The part that is filled, as it is drawn */
	int32_t shown;
};

/* As large as its parent, without a look of its own but the round ends of a bar, which radius
 * changes: for the object of a shape, before the styles of the page */
void shape_reset(lv_obj_t *obj);

/* The shape an element asks for, with nothing filled. It is the object's for as long as that is */
void shape_init(struct shape *s, lv_obj_t *obj, const struct ui_node *node);

/* Have so much filled, or as much as there can be, and only what changes drawn again. It is on its
 * way to the part to, which is the same one at rest */
void shape_show(struct shape *s, int32_t part, int32_t to);

/* Draw it, for the object's LV_EVENT_DRAW_MAIN */
void shape_draw(const struct shape *s, lv_layer_t *layer);

/* The way a finger goes from nothing to all of a bar, in px, at least 1 */
int32_t shape_length(const struct shape *s);

/* Where a value is between two others: 0 at min, or below it, SHAPE_WHOLE at max, or above it, and
 * 0 for a max that is not above min */
int32_t shape_part(int32_t value, int32_t min, int32_t max);

/* A color as the layer has it: darker under a finger, with all that is around it. The opacity is
 * layer->opa */
lv_color_t shape_color(const lv_layer_t *layer, lv_color_t color);

#endif /* GUI_LOADER_SHAPE_H */
