/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The part of the Settings controller (settings.c) behind the page for Do Not Disturb and the one
 * with the ways to turn it on, on the GUI thread: until when it is on, and its switch.
 */

#ifndef JANUS_WM_SETTINGS_QUIET_H
#define JANUS_WM_SETTINGS_QUIET_H

#include "datacenter/datacenter.h"
#include "runtime/abi.h"

#include <stdbool.h>

/* State "preferences/quiet", what the two pages show */
extern const struct dc_topic preferences_quiet;

/* Settings comes to the front, or has left it. -1 without memory for it */
int quiet_page_enter(void);
void quiet_page_leave(void);

/* An event of preferences/ui; whether it was one of these */
bool quiet_page_event(const struct rtm_event *event);

#endif /* JANUS_WM_SETTINGS_QUIET_H */
