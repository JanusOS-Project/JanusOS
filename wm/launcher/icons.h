/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The launcher's icons: how each destination is drawn on the grid, and the cache of icons drawn
 * ahead while the menu is open.
 */
#ifndef LAUNCHER_ICONS_H
#define LAUNCHER_ICONS_H

#include "model.h"
#include "lvgl.h"

/* Another number whenever an icon would be drawn otherwise at the same place and size: with each
 * minute, for the clock, and each change of the language, for the letter of a title */
unsigned launcher_artwork(void);
/* The icon of a destination, NULL for the watch face's */
void launcher_icon_paint(lv_layer_t *layer, const struct honey_cell *c, const struct apps_desc *app,
			 lv_opa_t opa);
void launcher_icons_open(lv_obj_t *owner, const struct launcher_model *model);
void launcher_icons_close(void);
/* The grid has moved, or come to rest: which tiles to have next */
void launcher_icons_update(const struct honey_motion *pan);
/* A frame of a motion begins: have the clock's tile, which goes with each minute. It is made here
 * then, as painting one icon in every frame takes longer: the others cannot be drawn in one pass */
void launcher_icons_moving(void);
/* The icon of a cell. While the grid or something over it moves it is shrunk from its tile, which
 * takes less time than painting it; otherwise it is as launcher_icon_paint() draws it */
void launcher_icon_draw(lv_layer_t *layer, unsigned index, const struct honey_cell *cell,
			lv_opa_t opa, bool moving);
/* The tile that launcher_icon_draw() would draw and where, or false if it would paint the icon.
 * Who draws them tells how many with launcher_icons_drawn() */
bool launcher_icon_tile(unsigned index, const struct honey_cell *cell, lv_opa_t opa, bool moving,
			struct gui_tile *out);
void launcher_icons_drawn(unsigned count);

#endif
