/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief The layer stack: which gestures count, by what is on top.
 *
 * Each layer is a name, the gestures that count while it is on top, one rule each: drags, and
 * holds, and what the crown does while it is on top. The layer on top alone takes a drag or a
 * hold, by the first of its rules that fits it; none of the layers below gets it, whatever it is.
 * A layer without a rule for holds leaves them to LVGL, as an app's own long presses. A crown
 * event goes the same way, to the layer on top alone: wm_input(). All of it on the gui thread.
 */
#ifndef WM_LAYER_H
#define WM_LAYER_H

#include "gui/gesture.h"
#include "wm/input.h"

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/** A rule's edge for a drag from anywhere; the one to give a rule for holds. */
#define LAYER_ANY_EDGE (-1)

/** A gesture of a layer's. */
struct layer_rule {
	/** Which way the drag goes, or #GESTURE_HOLD for a hold. */
	enum gesture_dir dir;
	/** The edge it starts from, an enum gesture_edge, or #LAYER_ANY_EDGE. */
	int edge;
	/**
	 * Takes the drag: returns a transition to follow it, as for gesture_begin_cb, or
	 * #GESTURE_LATER while that is not ready. A drag that is the layer's, but moves nothing
	 * now, is #GESTURE_TAKEN; NULL leaves the press to LVGL and what it is on. For a hold,
	 * returns #GESTURE_TAKEN once it has done what the hold is for, or NULL.
	 */
	struct tr_run *(*begin)(const struct gesture *g, void *user);
	/** For begin. */
	void *user;
	/** What it does, for CONFIG_JANUS_GESTURE_LOG, e.g. "back"; NULL is printed as "?". */
	const char *what;
	/**
	 * begin only starts a transition, which can go back: it may be asked for one while the
	 * finger may still tap (struct gesture, trial).
	 */
	bool follows;
};

/** A layer. */
struct layer {
	/** Its name, for the wm command and the tests, e.g. "root" or "app". */
	const char *name;
	/** The gestures that count while it is on top, looked at in order. */
	const struct layer_rule *rules;
	/** How many. */
	size_t nrules;
	/**
	 * How far from its edge, in px, a drag of a rule with one may still start; 0 for
	 * CONFIG_JANUS_GESTURE_EDGE_PX. The glass sees a finger that comes over its rim late, the
	 * farther in the quicker it is, and seldom going straight: with a reach of its own the
	 * layer gets one that goes up to twice as far aside as well (#GESTURE_SLANTED). Only for a
	 * layer on which nothing else wants a drag that way.
	 */
	int32_t reach;
	/** Prevent automatic blanking only while this layer is on top. */
	bool keep_visible;
	/**
	 * Optional: takes a crown event while this layer is on top, alone. Returns whether it took
	 * it; NULL, nobody does, and the layers below are never asked. See wm_input().
	 */
	bool (*input)(const struct layer *layer, const struct wm_input *ev);
	/**
	 * Optional, for a layer with a rule from an edge: a finger has gone down within its reach
	 * of that edge while this layer is on top, @p down. Returns whether the rule could take a
	 * drag from there now, for which a widget under the finger has to wait; it could if this is
	 * NULL. What the drag would move can be made ready: this is called again, without @p down,
	 * once that press is over, whatever came of it and wherever the layer is by then.
	 */
	bool (*near)(enum gesture_edge edge, bool down);
	/**
	 * Optional: told that the layer above it was removed and it is on top again. Called from
	 * layer_remove(), in the middle of what its caller does: only queue work here.
	 */
	void (*uncovered)(void);
	/**
	 * Optional, for a layer that is there for the moment only, as a menu or an alert: the
	 * screen went dark. Takes the layer off, at once and without a motion. NULL, and it is
	 * there again as the screen lights, as an app is.
	 */
	void (*dark)(void);
};

/**
 * @brief Give the drags to the layer on top; once.
 *
 * Without a pointer input device there are no drags, and the layers are kept all the same.
 *
 * @retval 0  Done, drags or none.
 * @retval -1 gesture_init() failed.
 */
int layer_init(void);

/**
 * @brief Put a layer on top.
 *
 * @param l The layer, kept by the caller until it is removed.
 * @retval 0  Done.
 * @retval -1 @p l is NULL or in the stack already, a modal layer is on top, or there are
 *            CONFIG_JANUS_LAYER_MAX layers.
 */
int layer_push(const struct layer *l);

/**
 * @brief Put a modal layer on top: nothing goes over it until it is removed.
 *
 * While it is there no other layer can be pushed, and covered pages cannot start navigation. The
 * press a finger is on is over: a drag goes back, and LVGL ignores the finger until it lets go.
 *
 * @param l The layer, kept by the caller until it is removed.
 * @retval 0  Done.
 * @retval -1 As for layer_push(), and if there is a modal layer already.
 */
int layer_push_modal(const struct layer *l);

/**
 * @brief Tell whether a modal layer is on top.
 *
 * @return True from layer_push_modal() until that layer is removed.
 */
bool layer_modal(void);

/**
 * @brief Take a layer out, on top or not.
 *
 * @param l The layer; ignored if it is not in the stack.
 */
void layer_remove(const struct layer *l);

/**
 * @brief Tell which layer is on top.
 *
 * @return The layer, or NULL if there is none.
 */
const struct layer *layer_top(void);

/**
 * @brief Tell how many layers there are.
 *
 * @return How many.
 */
size_t layer_count(void);

/**
 * @brief Tell which layer is at a place in the stack.
 *
 * @param i Its place, 0 at the bottom.
 * @return The layer, or NULL if @p i is layer_count() or more.
 */
const struct layer *layer_at(size_t i);

/**
 * @brief Set the screen of LVGL's that the pages are on.
 *
 * @param screen It stays for good: that of the page manager, which sets it in pm_init().
 */
void layer_set_screen(lv_obj_t *screen);

/**
 * @brief Tell which screen of LVGL's the pages are on, the root's and the menu's among them.
 *
 * Something that covers all of them may have a screen of its own loaded in its place: the pages
 * stay as they are and are not drawn meanwhile. What is built among them goes here, whatever is
 * loaded.
 *
 * @return The screen; before layer_set_screen() the one that is loaded.
 */
lv_obj_t *layer_screen(void);

#ifdef __cplusplus
}
#endif

#endif /* WM_LAYER_H */
