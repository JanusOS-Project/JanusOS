/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * What a slide, the gestures and the other pictures need of the stills (still.c) beyond
 * gui/still.h. A slide has a page lent from still_take() to still_give(), its picture with it.
 */
#ifndef GUI_COMPOSITOR_STILL_H
#define GUI_COMPOSITOR_STILL_H

#include "gui/compositor.h"
#include "gui/still.h"

/*
 * Lend a page to a slide, which hides it: its still, as the page is now, with its one reference,
 * or 0 if there is none; the slide then draws a picture itself. Until still_give() what changes of
 * the page is noted all the same
 */
gui_surface_t still_take(lv_obj_t *page);
/* Draw what has been noted meanwhile into the picture of a page that is lent */
void still_update(lv_obj_t *page, gui_surface_t picture);
/*
 * The slide is done with a page and its picture, 0 for none, whose reference is given back. It
 * stays if the page is one that gui_still_pages() asked for. The page may be gone by now
 */
void still_give(lv_obj_t *page, gui_surface_t picture);
/*
 * The still of a page for another picture's owner, with a reference of its own: 1 and the picture
 * once it shows the page as it is now; 0 after drawing so many rows of what has changed, with more
 * to draw; -1 without a still, or while the page moves by itself, but for one in sight of which
 * nothing has changed since the still was drawn
 */
int still_share(lv_obj_t *page, unsigned int rows, gui_surface_t *out);

/* Every widget there is may look another, as the outlines of a font have come */
void still_changed_all(void);

/* A finger goes down: what is noted is drawn while it has not moved yet */
void still_touch(void);
/* Something has moved: the stills are drawn again once all is calm */
void still_unsettle(void);
/* The still needed least goes, as another picture needs its room: whether there was one */
bool still_yield(void);

#endif /* GUI_COMPOSITOR_STILL_H */
