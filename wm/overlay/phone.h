/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The panels a phone brings up (docs/architecture/system-surfaces.md, "Phone panels"): the number
 * to compare when one wants to be paired with, and the screen by which the watch is found. They
 * share the modal slot with the battery panel, which gives way. GUI thread only.
 */

#ifndef JANUS_PHONE_OVERLAY_H
#define JANUS_PHONE_OVERLAY_H

#include <stdbool.h>

/* Follow "phone/pairing" and "phone/locate", once the data center and the GUI are up */
void phone_panel_start(void);

/* Open a panel that had to wait for its turn. Cheap when there is none */
void phone_panel_poll(void);

/* Whether there is a panel, shown or on its way */
bool phone_panel_active(void);

/* Whether somebody waits at the phone for an answer, with a panel or before there could be one */
bool phone_panel_wanted(void);

/* Give way to the power menu. A panel still wanted comes back by phone_panel_poll() */
void phone_panel_yield(void);

#endif
