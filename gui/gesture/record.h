/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief What a finger did and what came of it, a few lines for each press, to look at a real one
 *        (CONFIG_JANUS_GESTURE_RECORD). Nothing at all without.
 */
#ifndef GUI_GESTURE_RECORD_H
#define GUI_GESTURE_RECORD_H

#include "gui/gesture.h"

#ifdef CONFIG_JANUS_GESTURE_RECORD
/** @brief A finger goes down. What is kept of the press before is printed by now. */
void record_press(lv_point_t at, uint32_t t);
/** @brief A point of it, the one it lifts at included. */
void record_point(lv_point_t at, uint32_t t);
/** @brief The receiver was asked for a drag, and said that. */
void record_asked(const struct gesture *g, const struct tr_run *run);
/** @brief What the finger drags has moved: the first time counts, and the frame that shows it. */
void record_moved(void);
/** @brief What the finger drags is under it: the first time counts. */
void record_caught(void);
/** @brief The finger has let go of it, so far on and so fast, and whether it goes all the way. */
void record_let_go(int32_t dist, int32_t v, bool commit);
/** @brief The finger is off the glass: it is printed a little later. */
void record_lift(void);
#else
static inline void record_press(lv_point_t at, uint32_t t)
{
	LV_UNUSED(at);
	LV_UNUSED(t);
}

static inline void record_point(lv_point_t at, uint32_t t)
{
	LV_UNUSED(at);
	LV_UNUSED(t);
}

static inline void record_asked(const struct gesture *g, const struct tr_run *run)
{
	LV_UNUSED(g);
	LV_UNUSED(run);
}

static inline void record_moved(void)
{
}

static inline void record_caught(void)
{
}

static inline void record_let_go(int32_t dist, int32_t v, bool commit)
{
	LV_UNUSED(dist);
	LV_UNUSED(v);
	LV_UNUSED(commit);
}

static inline void record_lift(void)
{
}
#endif

#endif /* GUI_GESTURE_RECORD_H */
