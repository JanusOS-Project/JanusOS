/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * JanusOS display handoff on the GUI thread.
 */

#ifndef JANUS_SCREEN_STATE_H
#define JANUS_SCREEN_STATE_H

#include "datacenter/topics/system.h"

/* Publish the state of the panel, and poll window management only while it is on. */
void main_screen_state(enum dc_screen_state state);

#endif
