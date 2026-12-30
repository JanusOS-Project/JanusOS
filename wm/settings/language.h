/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The Language page's part of the Settings controller (settings.c), on the GUI thread: whose the
 * watch's language is, the phone's or its user's, and which.
 */

#ifndef JANUS_WM_SETTINGS_LANGUAGE_H
#define JANUS_WM_SETTINGS_LANGUAGE_H

#include "datacenter/datacenter.h"

/* preferences/language.mode, which the page's Whens name by their numbers */
enum language_mode {
	/* No phone is known, and there is no phone's language to choose */
	LANGUAGE_NO_PHONE,
	/* A phone is known, and the user has chosen a language all the same */
	LANGUAGE_CHOSEN,
	/* The language is the phone's */
	LANGUAGE_OF_PHONE,
};

/* State "preferences/language", which decides alone which row of the page has the mark */
extern const struct dc_topic preferences_language;

/* Settings comes to the front, or has left it. -1 without memory for it */
int language_enter(void);
void language_leave(void);

/* A row is tapped: the language's with this code, or the phone's */
void language_choose(const char *code);
void language_follow_phone(void);

#endif /* JANUS_WM_SETTINGS_LANGUAGE_H */
