/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Opaque RGB565 pictures at exact sample positions, with rounded or circular clips, and the
 * drawing of many of them in one pass. The GUI thread only.
 */
#ifndef GUI_COMPOSITOR_SAMPLE_H
#define GUI_COMPOSITOR_SAMPLE_H

#include "gui/compositor.h"

/* RGB565 pixels to write: those of an area, its first at base */
struct pixels {
	uint8_t *base;
	uint32_t pitch;
	lv_area_t area;
};

/* Whether sample_paint() can draw this: an RGB565 picture that is not turned */
bool sample_able(const struct gui_tile *tile);
/* How much of a picture shows, in the 32nds that a blend counts in */
#define SAMPLE_ALL	   32U
#define SAMPLE_OF(opacity) (((unsigned)(opacity) + 4U) >> 3)
/* Draw what of a picture is inside the clip and the pixels; one that is not opaque over what is
 * there, or on_black, which leaves what is there unread */
void sample_paint(const struct pixels *to, const struct gui_tile *tile, const lv_area_t *clip,
		  bool on_black);
/* So many 32nds of the light of a row, as a blend over black leaves them */
void sample_dim(uint16_t *out, const uint16_t *in, int count, unsigned light);

/* Pictures under one clip, among those of a scene from back to front */
struct mosaic_run {
	lv_area_t clip;
	unsigned count;
};

/* The pictures a scene consists of, of all its planes. In use until the layer has been drawn */
struct mosaic {
	struct gui_tile tiles[GUI_SCENE_TILES];
	struct mosaic_run runs[GUI_SCENE_PLANES];
	unsigned tile_count, run_count;
	lv_color_t ground;
};

/* The one mosaic, empty, or NULL while it is in use or the layer cannot take one */
struct mosaic *mosaic_begin(const lv_layer_t *layer);
/* Draw it over the whole clip of the layer */
void mosaic_draw(lv_layer_t *layer);

/* For the draw unit: whether a task is the mosaic or a gui_rows_draw() picture, and its drawing */
bool mosaic_task(const lv_draw_task_t *task);
void mosaic_paint(lv_layer_t *layer, lv_draw_task_t *task);

#endif
