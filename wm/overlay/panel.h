/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * What the panels that come by themselves have in common: when there is room for one, and the
 * pulse that says so. GUI thread only.
 */

#ifndef JANUS_PANEL_OVERLAY_H
#define JANUS_PANEL_OVERLAY_H

#include <stdbool.h>

/* Whether the screen is on: only then a panel is built and seen */
bool panel_lit(void);

/* Whether another panel, a finger or something that moves is in the way at this moment */
bool panel_occupied(void);

/* One pulse for something to look at, a pattern of haptics/play. Nobody hears whether there was
 * one: there is the screen */
void panel_vibrate(const char *pattern);

#endif
