/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * What the Phone page of Settings and the one over it do: ring the phone and forget it. And
 * whether there is one, for the pages that differ with it.
 */

#ifndef JANUS_WM_SETTINGS_PHONE_H
#define JANUS_WM_SETTINGS_PHONE_H

#include <stdbool.h>

/* phone/link: the watch knows a phone, here or away */
bool phone_known(void);

/* An event of the pages: "ringPhone" or "forgetPhone" */
void phone_event(const char *callback);

/* Settings leaves the foreground, or the page named has closed: what still waits for a reply that
 * would close a page or say something about it is dropped */
void phone_leave(void);
void phone_closed(const char *page);

#endif /* JANUS_WM_SETTINGS_PHONE_H */
