/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief The page manager: apps' pages, system pages, and the pages an app opens over its own.
 *
 * A system page is the window management's own, with no app and no thread: the watch face, and
 * later the pages either side of it. Its content is made by the system page itself, in the box the
 * page manager gives it; the page manager is still the only one that builds and deletes the pages
 * of the root. Each page is built in a box of its own, the size of the screen, hidden until shown;
 * the boxes share a place that is never scrolled, whatever slides past its edges. A page that asks
 * for another, with <page_open>, has its app's page of that name slide in over it from the right;
 * it is the page manager's from then on, on a stack, and a drag to the right from the left edge
 * takes the top one back off. A tap on a control with close="true" on that page, and pm_back(),
 * slide it off the same way by themselves. While there is one, the layer "app" is on top, with
 * that drag as its only gesture. Threads are not the page manager's. All of it on the gui thread.
 *
 * What is in the box of an app's page may change while the box stays: a page of the system's takes
 * the place of the app's own content and gives it back (docs/architecture/phone-features.md). The
 * new content is built beside the old one with the pm_swap_ functions, and takes the box at once.
 */
#ifndef WM_PAGE_MANAGER_H
#define WM_PAGE_MANAGER_H

#include "apps/apps.h"
#include "lvgl.h"
#include "wm/input.h"

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/** A page built: a box, and the app's page or the system page's content in it. */
struct pm_page;

/** A system page: the window management's own, with no app and no thread. */
struct pm_sys_page {
	/** Its name, for the "wm" command and the logs: "face". */
	const char *name;
	/**
	 * Make the content in @p host, a hidden box the size of the screen, with its bindings'
	 * current values already; on the gui thread. Returns the content, or NULL if it could not
	 * be made, having left nothing behind.
	 */
	lv_obj_t *(*create)(lv_obj_t *host);
	/**
	 * Delete what create() made, @p view being what it returned; the page manager deletes the
	 * box after. NULL if deleting the box is enough.
	 */
	void (*destroy)(lv_obj_t *view);
	/**
	 * A finger held still on the page, CONFIG_JANUS_GESTURE_HOLD_MS, while it is in the middle
	 * of the root; asked by the root only. On the gui thread. Returns 0 if it did what a hold
	 * is for, which takes the press, or -1 to leave the press to LVGL. NULL: holds on the page
	 * are LVGL's.
	 */
	int (*hold)(void);
	/**
	 * A crown turn while a layer shows the page: asked with @p view, what create()
	 * returned, and the event as the port sent it; on the gui thread. Returns
	 * whether the page took it. NULL: the page leaves turns.
	 */
	bool (*turn)(lv_obj_t *view, const struct wm_input *ev);
};

/**
 * @brief Make the place on the active screen where pages go, and take the pages' asks for
 *        others; once.
 *
 * @retval 0  Done.
 * @retval -1 It was called already, or out of memory.
 */
int pm_init(void);

/**
 * @brief Build a page of an app, in a hidden box the size of the screen.
 *
 * Its bindings have the current values already, so that it is right from its first frame.
 *
 * @param app  The app.
 * @param page The page's name, among the app's.
 * @return The page, or NULL if the app has no such page, it is built already in the language in
 *         use, it does not load, or pm_init() was not called.
 */
struct pm_page *pm_page_build(const struct apps_desc *app, const char *page);

/**
 * @brief Start building a page of an app in steps, without reading its files on the gui thread.
 *
 * pm_page_continue() takes the steps. The page holds its files from now on, is on no stack, and is
 * released by pm_page_drop(), unfinished too.
 *
 * @param app  The app.
 * @param page The page's name, among the app's.
 * @return The page, without a box as yet, or NULL if the app has no such page, its files cannot be
 *         asked for, pm_init() was not called or out of memory.
 */
struct pm_page *pm_page_request(const struct apps_desc *app, const char *page);

/**
 * @brief Take the next step of building a page.
 *
 * @param page The page, from pm_page_request().
 * @retval 1  It is complete, hidden in its box, as from pm_page_build(). Not to be called again.
 * @retval 0  Not yet: call it again in a later turn of the gui.
 * @retval -1 @p page is NULL or complete already, another one of it is built in the language in
 *            use, a file is missing or wrong, a resource has been replaced meanwhile, or out of
 *            memory. pm_page_drop() is still the caller's.
 */
int pm_page_continue(struct pm_page *page);

/**
 * @brief pm_page_request() with something else in the box than the page's own content.
 *
 * @param app     The app.
 * @param page    The page's name, among the app's.
 * @param instead A page of the system's, its file on drive S:, which gets none of the app's topics
 *                and events; or NULL for the page's own content.
 * @return As pm_page_request(). pm_acquire() does not find the page while it has something else.
 */
struct pm_page *pm_held_request(const struct apps_desc *app, const char *page, const char *instead);

/**
 * @brief pm_page_build() with something else in the box, as for pm_held_request().
 *
 * @param app     The app.
 * @param page    The page's name, among the app's.
 * @param instead As for pm_held_request().
 * @return As pm_page_build().
 */
struct pm_page *pm_held_build(const struct apps_desc *app, const char *page, const char *instead);

/**
 * @brief Start building what is to be in a page's box next, beside what is there.
 *
 * Out of sight and in steps, which pm_swap_continue() takes. pm_swap_take() or pm_swap_cancel()
 * ends it, and pm_page_drop() of the page's last owner does too.
 *
 * @param page    An app's page that is complete.
 * @param instead As for pm_held_request().
 * @retval 0  It has begun.
 * @retval -1 @p page is NULL, a system page or not complete, another content is under way already,
 *            or the files cannot be asked for.
 */
int pm_swap_request(struct pm_page *page, const char *instead);

/**
 * @brief Take the next step of building it.
 *
 * @param page The page.
 * @retval 1  It is complete, now or since an earlier call.
 * @retval 0  Not yet: call it again in a later turn of the gui.
 * @retval -1 Nothing is under way, or as for pm_page_continue(). pm_swap_cancel() is still the
 *            caller's.
 */
int pm_swap_continue(struct pm_page *page);

/**
 * @brief Tell what is to be in the box next, to fill in what its file leaves open.
 *
 * @param page The page.
 * @return The content, not in sight; NULL until it is complete or if @p page is NULL.
 */
lv_obj_t *pm_swap_view(const struct pm_page *page);

/**
 * @brief Put the new content in the box, and delete the old one in the same turn.
 *
 * @param page The page.
 * @retval 0  Done. pm_page_host() is the same box as before, shown or hidden as before.
 * @retval -1 There is no complete new content, or out of memory: nothing changes.
 */
int pm_swap_take(struct pm_page *page);

/**
 * @brief Give up what was to be in the box next, complete or not.
 *
 * @param page The page; ignored if NULL, or if nothing is under way.
 */
void pm_swap_cancel(struct pm_page *page);

/**
 * @brief Tell whether a page asked for with <page_open> is still being built.
 *
 * @return True until it starts to slide in or is given up.
 */
bool pm_open_pending(void);

/**
 * @brief Tell whether a page was built in another language than the one in use.
 *
 * Its texts have followed, its fonts and line metrics have not (gui_page_current()). Whoever keeps
 * it may build its successor beside it and drop it then.
 *
 * @param p The page.
 * @return True for an app's page of another language; false for any other, for a system page,
 *         which sees to its content itself, and for NULL.
 */
bool pm_page_stale(const struct pm_page *p);

/**
 * @brief Build a system page, in a hidden box the size of the screen, as pm_page_build() does.
 *
 * @param sp The system page, kept by the caller while the page is built.
 * @return The page, or NULL if @p sp or its create() is NULL, create() fails, it is built
 *         already, or pm_init() was not called.
 */
struct pm_page *pm_sys_page_build(const struct pm_sys_page *sp);

/**
 * @brief Release a page. Its last owner also destroys the view and host.
 *
 * @param p The page; ignored if NULL.
 */
void pm_page_drop(struct pm_page *p);

/**
 * @brief Tell a page's box, for a transition; the same for a system page.
 *
 * @param p The page.
 * @return Its box, or NULL if @p p is NULL.
 */
lv_obj_t *pm_page_host(const struct pm_page *p);

/**
 * @brief Show a page at once, without a transition; the same for a system page.
 *
 * @param p The page; ignored if NULL.
 */
void pm_page_show(struct pm_page *p);

/**
 * @brief Give a crown turn to a page, the one a layer shows.
 *
 * An app's page passes it to its crown targets, with the event's steps and phases, as
 * gui_crown_turn() does; a system page passes it to its turn operation, if it has one.
 *
 * @param p  The page.
 * @param ev The event.
 * @return Whether the page took the turn: false for no page, no event, a page with no view, a
 *         system page without a turn operation, or one none of whose crown targets is shown.
 */
bool pm_page_turn(const struct pm_page *p, const struct wm_input *ev);

/**
 * @brief Tell how many pages are open over an app's own.
 *
 * @return How many, up to CONFIG_JANUS_PM_DEPTH.
 */
size_t pm_depth(void);

/**
 * @brief Close the page on top of the stack, as an edge swipe does.
 *
 * The page below slides in from the left by itself, in CONFIG_JANUS_TR_SLIDE_MS, and the top
 * page is dropped as the slide ends; a press during the slide finishes it first. For a controller
 * that closes its page itself, for example once a reply has come. A control's close="true" takes
 * the same path. It closes whichever page is on top when it is called, which need not be the
 * caller's own if the user has opened or closed pages meanwhile. On the gui thread.
 *
 * @retval 0  The slide has started, or has ended at once with the page gone.
 * @retval -1 No page is open over another, or a slide of the top page or the one below it is
 *            under way, its push, a swipe or a close: nothing changes.
 */
int pm_back(void);

/**
 * @brief Close a page that has no more reason to be there, by its name and whatever it is at.
 *
 * One at rest slides off as with pm_back(). One that is still sliding in, sliding off or held by a
 * finger is where it was going first, and one still being built to open is given up. For a
 * controller whose page depends on something that changes by itself; what a user asks for, or
 * waits for, is pm_back()'s, which leaves the user's own movement alone. On the gui thread.
 *
 * @param name The page's name, among its app's.
 * @retval 0  The page is on its way out, or gone.
 * @retval -1 It is not the page on top of the stack, nor about to be: nothing changes.
 */
int pm_close(const char *name);

/**
 * @brief Bring the stack to rest, and tell the page on top of it.
 *
 * A page sliding in or off is where it was going at once, and one still being built to open is
 * given up.
 *
 * @return The box of the page on top, or NULL if none is open over an app's own.
 */
lv_obj_t *pm_settle(void);

/**
 * @brief Take another reference to a page of an app that is built already.
 *
 * It stays until each reference is released with pm_page_drop().
 *
 * @param app  The app.
 * @param path The page's file, as in its struct apps_page.
 * @return The page, or NULL if none is built, or not completely.
 */
struct pm_page *pm_acquire(const struct apps_desc *app, const char *path);

/**
 * @brief Close every page open over an app's own at once, without a slide.
 *
 * A slide is finished first, and a page still being built to open is given up. The app's own page
 * is shown.
 */
void pm_unwind(void);

/**
 * @brief Set what a crown press does while one of the stack's pages is on top, alone.
 *
 * The press goes to no one until this is set. NULL removes it.
 *
 * @param press The action: returns whether it took the press.
 */
void pm_set_press(bool (*press)(void));

/** What pm_set_destinations() takes. */
struct pm_destinations {
	/** A finger is on a control that names a destination. NULL: it has gone without a tap. */
	void (*expect)(const char *name);
	/** The tap: open it. 0, or -1 if it cannot be opened now. */
	int (*open)(const char *name);
};

/**
 * @brief Set what @c page="..." is for on a system page, which has no pages of its own: it names a
 *        destination of the launcher's.
 *
 * @param to Both functions; NULL in it removes them.
 */
void pm_set_destinations(struct pm_destinations to);

#ifdef __cplusplus
}
#endif

#endif /* WM_PAGE_MANAGER_H */
