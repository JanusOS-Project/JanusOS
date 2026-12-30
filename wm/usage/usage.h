/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * What the power diary (trace/usage.h) learns from the window management: the destination in
 * front, and the crown's part in the inputs. On the gui thread. Empty without the diary.
 */
#ifndef WM_USAGE_USAGE_H
#define WM_USAGE_USAGE_H

#include "wm/input.h"

#ifdef CONFIG_JANUS_USAGE
/* Every turn of the gui loop: tell a new destination in front */
void wm_usage_poll(void);

/* Every event of the crown: count a press, and a turn as it begins */
void wm_usage_input(const struct wm_input *ev);
#else
static inline void wm_usage_poll(void)
{
}
static inline void wm_usage_input(const struct wm_input *ev)
{
	(void)ev;
}
#endif

#endif /* WM_USAGE_USAGE_H */
