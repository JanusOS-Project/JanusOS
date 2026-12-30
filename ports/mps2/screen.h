/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The screen and its input, through the host's screen bridge. Private to the mps2 port, see
 * screen.c.
 */
#ifndef PORTS_MPS2_SCREEN_H
#define PORTS_MPS2_SCREEN_H

#include "lvgl.h"

#include <stdbool.h>

/* The display and its pointer; call from the gui thread after lv_init() */
lv_display_t *screen_create(void);
/* Take in what the bridge sent: input and its answers; call often from the gui thread */
void screen_poll(void);
/* Whether the program has turned the screen dark */
bool screen_dark(void);
/*
 * Tell the web page a value of the program's as it is now, from the gui thread: name is a data
 * center topic's, or one of its form, and text "FIELD=VALUE ...". The page keeps the last one of
 * each name. One too long for a line is not sent.
 */
void screen_value(const char *name, const char *text);

#endif /* PORTS_MPS2_SCREEN_H */
