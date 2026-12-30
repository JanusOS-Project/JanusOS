/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The Date & Time page's part of the Settings controller (settings.c), on the GUI thread: who sets
 * the clock, a phone or the watch's user, and the switch between the two.
 */

#ifndef JANUS_WM_SETTINGS_AUTOMATIC_H
#define JANUS_WM_SETTINGS_AUTOMATIC_H

#include "datacenter/datacenter.h"

/* preferences/clock.mode, which the page's Whens name by their numbers */
enum clock_mode {
	/* No phone is known, and the setting says nothing: the user sets the clock */
	CLOCK_NO_PHONE,
	/* A phone is known, and the user sets the clock all the same */
	CLOCK_BY_HAND,
	/* A phone sets the clock */
	CLOCK_AUTOMATIC,
};

/* State "preferences/clock", which decides alone what the page shows */
extern const struct dc_topic preferences_clock;

/* Settings comes to the front, or has left it. -1 without memory for it */
int automatic_enter(void);
void automatic_leave(void);

/* The switch is tapped */
void automatic_toggle(void);

/* What the services say now, which the page can be a moment behind or, after a tap, ahead of */
enum clock_mode automatic_mode(void);

#endif /* JANUS_WM_SETTINGS_AUTOMATIC_H */
