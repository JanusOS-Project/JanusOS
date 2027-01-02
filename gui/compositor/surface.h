/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * What the picture of a list that scrolls (scroll.c) needs of the surfaces beyond
 * gui/compositor.h: one that is drawn part by part, and the drawing of a list's content.
 */
#ifndef GUI_COMPOSITOR_SURFACE_H
#define GUI_COMPOSITOR_SURFACE_H

#include "gui/compositor.h"

/* What a list shows: the ground behind its children, and all of them but one */
struct surface_list {
	lv_obj_t *list;
	const lv_obj_t *but;
	lv_color_t ground;
};

/* What a picture may displace: pictures that are only kept in case they are of use, or nothing */
enum surface_need {
	SURFACE_NEEDED,
	SURFACE_SPARE,
};

/* Whether a picture has more than one owner: none may draw into it then, and one alone gives up no
 * memory with it */
bool surface_shared(gui_surface_t id);
/* An RGB565 picture that nothing is drawn into yet, with one owner; 0 without room for it */
gui_surface_t surface_blank(int32_t w, int32_t h, enum surface_need need);
/* What one picture shows, into another as large that is nobody else's: whether it could be */
bool surface_copy(gui_surface_t to, gui_surface_t from);
/*
 * Draw what a list shows into the part clip of a picture that covers the area to; both in the
 * display's coordinates. For the picture's only owner, between two frames.
 */
void surface_paint(gui_surface_t id, const lv_area_t *to, const lv_area_t *clip,
		   const struct surface_list *what);
/* Whether LVGL draws an object as it is, without a layer of its own, and nothing outside it */
bool surface_plain(const lv_obj_t *obj);

/* The picture of the list goes, as another surface needs its room: whether there was one */
bool scroll_give(void);

#endif
