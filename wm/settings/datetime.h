/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The part of the Settings controller (settings.c) behind the pages that set the date and the time
 * by hand, on the GUI thread: the edit their Pickers show and change, one for both, and Set, which
 * sets the clock to it.
 */

#ifndef JANUS_WM_SETTINGS_DATETIME_H
#define JANUS_WM_SETTINGS_DATETIME_H

#include "datacenter/datacenter.h"
#include "runtime/abi.h"

/* State "preferences/edit", what the Pickers show */
extern const struct dc_topic preferences_edit;

/* Settings comes to the front: a new edit, which follows the clock. -1 without memory for it */
int datetime_enter(void);

/* Settings has left the front, with a page open or not: no reply is waited for */
void datetime_leave(void);

/* An event of preferences/ui; another page's is left alone */
void datetime_event(const struct rtm_event *event);

/* One of the two pages is gone, whatever closed it and before or after datetime_leave(): its edit
 * is dropped, no reply is waited for, and the next one opens on the clock's time */
void datetime_closed(void);

/* A phone sets the clock from now on: a page that sets it by hand closes, and nothing is sent */
void datetime_taken(void);

#endif /* JANUS_WM_SETTINGS_DATETIME_H */
