/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */
/**
 * @file
 * @brief Stills: pictures of pages at rest, ready for the slide that may come.
 *
 * A slide (gui/transition.h) moves pictures of two pages. Drawing them takes longer than a finger
 * waits, so the owner of the pages says which ones a slide could show next, and they are drawn
 * ahead, in steps, once nothing has moved for a while. What changes of a page from then on is only
 * noted, and drawn when a finger goes down or the slide starts: a page that changes by itself costs
 * nothing while it rests (docs/architecture/graphics.md, "Pages at rest").
 *
 * Any page will do, an app's, a system page or a watch face, if it is opaque and draws nothing
 * outside its box. The stills go when their memory is needed. All calls are the GUI thread's.
 */
#ifndef GUI_STILL_H
#define GUI_STILL_H

#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

/** How many pages at most can be asked for: the one in front and one on either side. */
#define GUI_STILL_PAGES 3

/**
 * @brief Say which pages the next slide can show.
 *
 * Their stills are drawn once nothing moves, and those of any other page go, but for one a slide is
 * moving. To be called again when the pages change; the same pages again have what has changed of
 * them drawn once more. A page that is deleted is forgotten.
 *
 * @param pages Their boxes, the one needed most first: the last ones go first when memory is short.
 * @param count How many, at most #GUI_STILL_PAGES; 0 for none.
 */
void gui_still_pages(lv_obj_t *const *pages, unsigned int count);

/**
 * @brief Draw a part of one page's still now, for a slide that is about to be asked for.
 *
 * The page need not be one of gui_still_pages(). Its still displaces those of others. A screen that
 * shows nothing but a page with a still has that one.
 *
 * @param page The page's box, which may be hidden.
 * @param rows How many rows to draw at most.
 * @return 1 if the still is there and shows the page as it is, 0 if there is more to draw, or -1 if
 *         it cannot have one, for want of memory or as it is not opaque: the slide does without.
 */
int gui_still_step(lv_obj_t *page, unsigned int rows);

/**
 * @brief Tell that a widget changes, on a page that LVGL may not draw.
 *
 * LVGL tells of no change of a hidden page. Whoever changes a widget that may be on one calls this
 * right before, as where the widget was tells what else has moved. It does nothing for a widget on
 * a page in sight or on one without a still.
 *
 * @param obj The widget, or the page itself; nothing happens for NULL.
 */
void gui_still_changed(lv_obj_t *obj);

/**
 * @brief Say which page is shown next, by an owner that shows no page itself.
 *
 * The launcher does so of the page a turn of the crown opens. Its still is drawn once and is needed
 * before those of gui_still_pages(), which stay asked for. What changes of the page later is only
 * noted, as with those: to be called again whenever the owner has come to rest. gui_capture_step()
 * then has the picture of the page from its still.
 *
 * @param page The page's box, which may be hidden; NULL for none any more: a still nobody else asks
 *             for goes.
 * @param soon Draw it between the frames of a motion, too, as visible content is. Otherwise nothing
 *             is drawn before all is at rest.
 */
void gui_still_next(lv_obj_t *page, bool soon);

/**
 * @brief Say that something is drawn over a page from here on, or no longer.
 *
 * What LVGL is told to draw again there then is not the page's, though it may still be in sight.
 * Whoever changes a widget of it says so, as on a hidden page (gui_still_changed()).
 *
 * @param page The page's box; nothing happens for one without a still.
 * @param covered Whether it is covered; hide or show the page itself while it is.
 */
void gui_still_cover(lv_obj_t *page, bool covered);

/**
 * @brief Say that what LVGL is told to draw again now is no page's content.
 *
 * To be put around objects that come over the pages or go, and pages that are shown or hidden
 * whole.
 *
 * @param quiet True before, false after; nests.
 */
void gui_still_quiet(bool quiet);

/**
 * @brief Give up stills until the heap has room for others again.
 *
 * To be called now and then while the GUI runs anyway. Does nothing with enough memory free, nor
 * within a second after gui_still_step(): what is made ready for a motion is kept for it.
 */
void gui_still_trim(void);

#ifdef __cplusplus
}
#endif

#endif /* GUI_STILL_H */
