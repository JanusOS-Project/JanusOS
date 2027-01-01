/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The part of the Settings controller (settings.c) behind the page for a time of day, on the GUI
 * thread: the beginning or the end of a period of a setting, whichever of them the row that opened
 * the page is for. A period more is two lines in daytime.c.
 */

#ifndef JANUS_WM_SETTINGS_DAYTIME_H
#define JANUS_WM_SETTINGS_DAYTIME_H

#include "datacenter/datacenter.h"
#include "runtime/abi.h"

#include <stdbool.h>

/* State "preferences/daytime", what the page's Pickers show */
extern const struct dc_topic preferences_daytime;

/* Settings comes to the front, or has left it. -1 without memory for it */
int daytime_enter(void);
void daytime_leave(void);

/* An event of preferences/ui; whether it was one of these */
bool daytime_event(const struct rtm_event *event);

/* The page is gone, whatever closed it: the edit is dropped, and no reply is waited for */
void daytime_closed(void);

#endif /* JANUS_WM_SETTINGS_DAYTIME_H */
