/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * What navigation.c and visit.c know of each other. Private to navigation.
 */
#ifndef JANUS_WM_NAVIGATION_VISIT_H
#define JANUS_WM_NAVIGATION_VISIT_H

#include "wm/layer.h"
#include "wm/navigation.h"

#include <stdbool.h>

/* navigation.c: nav_commit() with a layer of the caller's in place of the launched app's, whose
 * events launch_input() takes as it does those of that one. What is seen stays as it is: the caller
 * shows the destination and hides the page it covers, which leaving it shows again */
int launch_commit(nav_token_t token, const struct layer *layer);
bool launch_input(const struct layer *layer, const struct wm_input *ev);
/* The destination of the launch that is open, NULL without one */
const char *launch_name(void);

/* visit.c. Go back from the destination that is visited. False if none is */
bool visit_back(void);
/* A finger is on what may ask for a visit, and nothing else of a launch is open */
bool visit_expected(void);
/* End a visit at once and without a motion, however far it is: something else takes the screen */
void visit_end(void);

#endif /* JANUS_WM_NAVIGATION_VISIT_H */
