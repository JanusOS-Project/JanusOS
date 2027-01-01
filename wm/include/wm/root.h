/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief The root: a strip of places, one page in the middle, and a neighbour ready on each side.
 *
 * The strip is given once and never changes. Its pages, and what an app in the middle means, are
 * the provider's (struct root_ops), which navigation is. All of it on the gui thread.
 */
#ifndef WM_ROOT_H
#define WM_ROOT_H

#include "lvgl.h"

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

struct gesture;
struct pm_sys_page;
struct tr_run;
struct wm_input;

/** Immutable placement in the horizontal strip. Exactly one member is set. */
struct root_entry {
	const char *app;
	const struct pm_sys_page *sys;
};

/** The initializer of a struct root_entry for an app's place, by the app's name. */
#define ROOT_APP(name) { .app = (name) }
/** The initializer of a struct root_entry for a system page's place, by its struct pm_sys_page. */
#define ROOT_SYS(sp) { .sys = (sp) }

/**
 * A place's page, as the provider built it. Only the place in the middle and the two next to it
 * have one. The provider owns the handle and guarantees that the host lives until drop.
 */
struct root_view {
	/** Its box, for the slides; NULL for no page. */
	lv_obj_t *host;
	/** The provider's own, which the root only hands back. */
	void *handle;
};

/** What the provider does for the root, on the gui thread. */
struct root_ops {
	/** Build a place's page at once, hidden. Returns it, with a NULL host if it failed. */
	struct root_view (*build)(const struct root_entry *place);
	/** Release a page, a half built one of advance too; one that is all 0 is ignored. */
	void (*drop)(struct root_view view);
	/**
	 * A place is in the middle now: make its app the foreground app, or have none for a system
	 * page. Returns 0, or non-zero to refuse, which puts the page before back.
	 */
	int (*activate)(const struct root_entry *place);
	/** A finger is held on the middle page. Returns 0 if it was for that, which takes it. */
	int (*hold)(const struct root_entry *place);
	/** Returns whether the strip must stay as it is now: no slide, no hold, no root_focus(). */
	bool (*blocked)(void);
	/**
	 * Optional: build a place's page in steps, one for each call, from a view that is all 0.
	 * Returns 0 to be called again, 1 once the page is complete, with its host, and -1 if it
	 * failed. Without it, the neighbours are built with build, at once.
	 */
	int (*advance)(const struct root_entry *place, struct root_view *view);
	/** Optional: a crown press on the root. Returns whether the provider took it. */
	bool (*press)(void);
	/**
	 * Optional: a crown turn on the root, for the page in the middle, @p view. Returns whether
	 * the page took it.
	 */
	bool (*turn)(struct root_view view, const struct wm_input *ev);
	/**
	 * Optional, with advance: whether view is out of date and is to be built again by
	 * advance. It stays in its cell until its successor is ready.
	 */
	bool (*stale)(struct root_view view);
	/**
	 * Optional: a finger is down within reach of the lower edge, @p down, or that is over.
	 * Returns whether a drag up from there could be taken with that place in the middle.
	 */
	bool (*near)(const struct root_entry *place, bool down);
	/** Optional: such a drag, with that place in the middle, as struct layer_rule's begin. */
	struct tr_run *(*rise)(const struct root_entry *place, const struct gesture *g);
};

/**
 * @brief Show a strip, its page at @p center in the middle and that place activated; once.
 *
 * The neighbours are built after the first frame, or at once if the provider has no advance.
 *
 * @param strip    The places, @p n of them, checked by the caller and kept for good.
 * @param n        How many.
 * @param center   The place to start at.
 * @param provider Its operations, kept for good.
 * @retval 0  Attached, the page shown.
 * @retval -1 @p strip is NULL or @p center past its end, one is attached already, an operation that
 *            is not optional is missing, the page does not build, no layer may be pushed, or the
 *            place was refused. Nothing is attached.
 */
int root_attach(const struct root_entry *strip, size_t n, size_t center,
		const struct root_ops *provider);

/**
 * @brief Tell the app of the page in the middle.
 *
 * It need not be in front, or run: the menu and a launched app cover the root.
 *
 * @return Its name; NULL for a system page and before root_attach().
 */
const char *root_current(void);

/**
 * @brief Tell how many places the strip has.
 *
 * @return How many; 0 before root_attach().
 */
size_t root_size(void);

/**
 * @brief Tell the app of a place.
 *
 * @param i The place, from 0 at the left.
 * @return Its name; NULL for a system page's place and past the end.
 */
const char *root_app(size_t i);

/**
 * @brief Tell the system page of a place.
 *
 * @param i The place, from 0 at the left.
 * @return The system page; NULL for an app's place and past the end.
 */
const struct pm_sys_page *root_sys(size_t i);

/**
 * @brief Put another place in the middle at once, without a slide.
 *
 * The page is built first, if it is not there yet, so that a failure changes nothing. It comes
 * hidden, and the place is not activated: both are the caller's.
 *
 * @param index The place.
 * @retval 0  It is in the middle, now or already.
 * @retval -1 There is no such place, the provider blocks it, or the page does not build.
 */
int root_focus(size_t index);

/**
 * @brief Pause or resume building pages in the background, the neighbours and those gone stale.
 *
 * For whoever covers the root. Either way a page half built is dropped; resuming starts over with
 * what is missing.
 *
 * @param pause Whether to pause.
 */
void root_pause(bool pause);

/**
 * @brief Look for views gone stale.
 *
 * Those there are are built again, one after the other, in idle turns with the root on top, and
 * replaced with no finger on the screen.
 */
void root_refresh(void);

/**
 * @brief Tell which place is in the middle.
 *
 * @return Its index; 0 before root_attach().
 */
size_t root_index(void);

/**
 * @brief Tell the box of a place's page.
 *
 * @param i The place.
 * @return The box, the root's own: valid until the strip moves or the page is built again. NULL if
 *         the place is neither in the middle nor next to it, or its page is not built yet.
 */
lv_obj_t *root_host(size_t i);

#ifdef __cplusplus
}
#endif

#endif
