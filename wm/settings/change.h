/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The part of the Settings controller (settings.c) that changes one field of a setting, on the GUI
 * thread: a switch, a choice from a list or a bar, each an event of a page named in a table in
 * change.c. A page is one more line there and the field's topic in its bindings.
 */

#ifndef JANUS_WM_SETTINGS_CHANGE_H
#define JANUS_WM_SETTINGS_CHANGE_H

#include "datacenter/datacenter.h"
#include "runtime/abi.h"

#include <stdbool.h>
#include <stdint.h>

/* State "preferences/switches", what the switches of the pages show */
extern const struct dc_topic preferences_switches;

/* Settings comes to the front, or has left it. -1 without memory for it */
int change_enter(void);
void change_leave(void);

/* An event of preferences/ui; whether it was one of these */
bool change_event(const struct rtm_event *event);

/* A field of a settings state, by its name, or 0 while it is not known */
int64_t change_read(const struct dc_topic *state, const char *field);

/*
 * Ask the settings service for one field to be value, with the state's set command: reply and *call
 * are dc_call()'s, answered on the GUI thread in 2 s at most. DC_OK, or no reply comes.
 */
int change_send(const struct dc_topic *set, const char *field, int64_t value, dc_done_fn reply,
		void *user, dc_call_t *call);

#endif /* JANUS_WM_SETTINGS_CHANGE_H */
