/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief Transitions: one page slides in as another slides out, an image of the old one fades
 *        out over the new, or an image of a page zooms from one rectangle to another.
 *
 * Slides move pictures of two page hosts, or the hosts themselves where there is no
 * memory for the pictures. Fades place an image
 * over a live page. Zooms change the bounds of a supplied image or painter.
 * Each transition owns its participating objects until completion. Starting
 * another transition on either object finishes the old one first; a press settles a slide
 * (tr_settle()) so that the next goes on from where the pages are. Unrelated
 * transitions continue independently. All calls run on the GUI thread.
 */
#ifndef GUI_TRANSITION_H
#define GUI_TRANSITION_H

#include "gui/compositor.h"
#include "lvgl.h"

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** A transition's progress when it is done: the incoming page in place. */
#define TR_ONE 1024

/** Which side the incoming page comes from. */
enum tr_from {
	/** From the right, going on: to the app on the right, into a page under this one. */
	TR_FROM_RIGHT,
	/** From the left, going back: to the app on the left, back from a page. */
	TR_FROM_LEFT,
};

/** It follows a finger: tr_drag() gives its progress until tr_release(). */
#define TR_DRAG (1u << 0)

/** A transition running. */
struct tr_run;

/**
 * @brief Start a transition from one page to another.
 *
 * The stills of both pages (gui/still.h) move, and pictures drawn now of one without. What
 * changes of a page meanwhile shows at the end, when the page itself does; a caller that knows of
 * the slide before draws the stills ahead. Without memory for both pictures the two
 * hosts are translated instead, and have their offsets back on completion. That is
 * not the caller's choice: every slide goes the same way. #TR_DRAG gives the caller
 * control until release. An automatic slide runs for CONFIG_JANUS_TR_SLIDE_MS. The
 * callback sees only the final page visible and receives true when that page is @p in.
 *
 * @param in    The incoming page's box; it may be hidden.
 * @param out   The outgoing page's box, of the same size, beside it.
 * @param from  Where @p in comes from.
 * @param flags #TR_DRAG, or zero.
 * @param done  Called at the end, with @p user and whether @p in is the one shown; or NULL.
 * @param user  For @p done.
 * @return A running transition, or NULL if the objects are invalid or in use,
 *         no instance is available, or the slide has already completed inline.
 *
 */
struct tr_run *tr_start(lv_obj_t *in, lv_obj_t *out, enum tr_from from, unsigned int flags,
			void (*done)(void *user, bool completed), void *user);

/**
 * @brief Fade from one page to another: an image of the old one, over the new, goes from
 *        opaque to clear in CONFIG_JANUS_TR_FADE_MS.
 *
 * @p in is shown at once and takes input from the start; @p out is shown, put in front of its
 * siblings, which the caller has made to cover @p in, and made not to take input. At the end
 * @p out is hidden, with no opacity of its own left, and @p done is called with true: a fade has no
 * way back, even when tr_finish(r) ends it. Deleting @p out is the caller's, once it is done.
 *
 * @param in   The new page's box; it may be hidden.
 * @param out  The old page's image, made by the caller, as with lv_snapshot_take().
 * @param done Called at the end, with @p user and true; or NULL.
 * @param user For @p done.
 * @return The transition, or NULL if @p in or @p out is NULL, or they are the same, or unavailable;
 *         then nothing has changed and @p done is not called.
 */
struct tr_run *tr_fade(lv_obj_t *in, lv_obj_t *out, void (*done)(void *user, bool completed),
		       void *user);

/**
 * @brief Zoom an image of a page from one rectangle to another, in CONFIG_JANUS_TR_ZOOM_MS.
 *
 * @p img is shown, made not to take part in its parent's layout nor take input, and put in
 * front of its siblings, at @p from; each frame then moves its edges evenly towards @p to, and
 * the radius of its corners from @p r_from towards @p r_to.
 *
 * If @p img's source is an RGB565 image, as lv_snapshot_take() makes of an opaque page, the zoom
 * scales it, each pixel the average of those of the image it covers, into a buffer of its own
 * the size of the larger rectangle, with the corners black, and @p img shows that buffer at its
 * own size while it zooms: so whatever is under the corners must be black for them to look
 * round. That buffer is all the memory a zoom takes, an RGB565 picture of the larger rectangle;
 * it goes at the end.
 *
 * Otherwise, or with no memory for the buffer, @p img stretches its source to its own size,
 * without antialiasing, which takes no layer the size of the image; while a radius is not 0
 * @p img is put in a box of the zoom's own, in its place, that clips it to its corners, which
 * takes two layers a frame, ARGB8888, as wide as the box and as high as the radius.
 *
 * At the end @p img shows its own source again, stretched to @p to, with its own parent and no
 * box, and @p done is called with true: a zoom has no way back, even when tr_finish(r) ends it.
 * After a zoom with a buffer of its own that ends smaller than its source, though, the source
 * itself is scaled to @p to as the frames were, in its own memory, corners black, and @p img
 * shows it so: if the source is an LVGL draw buffer one may write to (lv_draw_buf_create()), as
 * lv_snapshot_take() makes, and is no smaller than @p to either way. The source is then a picture
 * of @p to, and a zoom of it back up is of that picture. Deleting @p img and its source is the
 * caller's, once it is done.
 *
 * A custom-drawn object can also be used. Its painter receives the new geometry and corner radius
 * through the object on each redraw.
 *
 * @param img    The page's image, an lv_image made by the caller.
 * @param from   Where @p img starts, in its parent's coordinates, as with lv_obj_set_pos().
 * @param to     Where it ends.
 * @param r_from The radius of its corners at the start; 0 for square ones.
 * @param r_to   The radius at the end.
 * @param done   Called at the end, with @p user and true; or NULL.
 * @param user   For @p done.
 * @return The transition, or NULL if @p img, @p from or @p to is NULL, a rectangle is empty or a
 *         radius below 0; then nothing has changed and @p done is not called.
 */
struct tr_run *tr_zoom(lv_obj_t *img, const lv_area_t *from, const lv_area_t *to, int32_t r_from,
		       int32_t r_to, void (*done)(void *user, bool completed), void *user);

/**
 * @brief Have a screen come up from below over another one, or go down again, on a spring.
 *
 * Both are screens of LVGL's, opaque and as large as the display, and one of them is loaded. Their
 * stills (gui/still.h) move, and pictures drawn now of one without, so a caller draws the stills
 * ahead. The screen the motion leads to is loaded at once, or as a finger lets go, and takes input
 * from then on. In @p done the other one may be deleted. Without memory for the pictures nothing
 * moves, and the screen changes at once, or as the finger lets go.
 *
 * A sheet that is under way over that screen turns round where it is, at the speed it has, or stays
 * there for the finger to move. The transition it was is over then, and its @p done not called.
 *
 * @param sheet  The screen above.
 * @param under  The one it covers, which stays where it is.
 * @param up     Whether the sheet comes, rather than goes.
 * @param radius The radius of its corners, in px: that of the panel's, which hide them once it is
 *               there.
 * @param flags  #TR_DRAG, or zero.
 * @param done   Called at the end, with @p user and whether the sheet went where it was to; or
 *               NULL.
 * @param user   For @p done.
 * @return The transition, or NULL if it is over already or a screen is unavailable; @p done has not
 *         been called for the latter.
 */
struct tr_run *tr_sheet(lv_obj_t *sheet, lv_obj_t *under, bool up, int32_t radius,
			unsigned int flags, void (*done)(void *user, bool completed), void *user);

/**
 * @brief Tell where the upper edge is of the sheet that is on its way, for what measures it.
 *
 * @return How far it is below the top of the screen, in px, as it was placed last; -1 without one.
 */
int32_t tr_sheet_top(void);

/**
 * @brief Tell how far what a finger drags is behind it as it takes hold of it.
 *
 * A sheet that comes up is drawn by its upper edge, and the finger goes down above that. Anything
 * else a finger has wherever it goes down, and so a sheet on its way that it goes down on.
 *
 * @param r  A #TR_DRAG transition that has not been moved yet.
 * @param at Where the finger went down, on the display.
 * @return How many px more than the finger it has to go to be under it, 0 or more.
 */
int32_t tr_behind(const struct tr_run *r, lv_point_t at);

/**
 * @brief Move a #TR_DRAG transition to where the finger has got.
 *
 * @param r The transition; ignored if it is NULL, over, let go, a fade or a zoom.
 * @param p Its progress, 0 to #TR_ONE; clamped.
 */
void tr_drag(struct tr_run *r, int32_t p);

/**
 * @brief Let a #TR_DRAG transition go.
 *
 * It slides the rest of the way by itself, all the way or back to 0, taking as much of
 * CONFIG_JANUS_TR_SLIDE_MS as is left of the way.
 *
 * @param r        The transition; ignored if it is NULL, over, let go already, a fade or a
 *                 zoom.
 * @param complete Go all the way, rather than back.
 */
void tr_release(struct tr_run *r, bool complete);

/**
 * @brief Bring a transition to its end at once.
 *
 * A slide sliding by itself ends where it was going; one still following a finger goes back. A
 * fade ends faded out, a zoom at its end rectangle. Its done is called before this returns.
 *
 * @param r The transition; ignored if it is NULL or over.
 */
void tr_finish(struct tr_run *r);

/**
 * @brief Bring all transitions to their ends at once, as tr_finish() does.
 *
 * For what comes over all pages. Their callbacks may have started others: those go the same way.
 */
void tr_finish_all(void);

/**
 * @brief Have a slide over for its caller at once, as a press needs it, without a jump on the
 *        screen.
 *
 * A slide sliding by itself ends as with tr_finish(): the page it was going to is shown and takes
 * input, its done is called before this returns, and tr_for() and tr_serial() know no transition
 * any more. Its pictures go the rest of the way in front of the page, and tr_busy() tells so. What
 * a finger changes of the page shows in its picture (gui_still_changed()). The
 * next slide of that page takes them along from where they are, so both pages and the new one move
 * on side by side; hiding or deleting the page ends them. A sheet that is not held by a finger is
 * over for its caller in the same way. A slide that moves the pages themselves, and any other
 * transition, is brought to its end as by tr_finish().
 *
 * @param r The transition; ignored if it is NULL or over.
 */
void tr_settle(struct tr_run *r);

/**
 * @brief Tell which transition an object takes part in.
 *
 * @param obj The incoming or outgoing page's box, or the image that fades or zooms.
 * @return The transition running on it, or NULL if there is none or @p obj is NULL.
 */
struct tr_run *tr_for(lv_obj_t *obj);

/**
 * @brief Tell a transition's number, by which whoever keeps the pointer knows it again.
 *
 * A struct tr_run is used again for a later transition once this one is over, with another number.
 *
 * @param r The transition.
 * @return Its number, or 0 if it is NULL or over.
 */
uint32_t tr_serial(const struct tr_run *r);

/**
 * @brief Let a #TR_DRAG transition go as tr_release() does, on from the finger's speed.
 *
 * @param r        The transition; ignored as for tr_release().
 * @param complete Go all the way, rather than back.
 * @param velocity How fast its progress was growing, in progress a second, #TR_ONE being all the
 *                 way; negative if the finger was going back.
 */
void tr_fling(struct tr_run *r, bool complete, int32_t velocity);

/**
 * @brief Tell whether a transition is running.
 *
 * @return true from tr_start(), tr_fade() or tr_zoom() until its end, or until the pictures of a
 *         slide that tr_settle() ended are there.
 */
bool tr_busy(void);

#ifdef __cplusplus
}
#endif

#endif /* GUI_TRANSITION_H */
