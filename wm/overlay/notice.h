/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The system notice (docs/architecture/system-surfaces.md, "System notice"): one line of
 * translated text near the bottom of the screen for NOTICE_MS, on LVGL's top layer, over
 * whatever is shown. It takes no input and is no layer: a tap under it reaches the page, and the
 * crown goes to the top layer as before. A newer notice replaces the one shown, and the screen
 * leaving DC_SCREEN_ON removes it.
 *
 * Window management's alone: this header is outside wm/include/, so no other layer has it on its
 * include path, and the main build's wm_notice_callers CTest fails when an object outside
 * janus_wm, but for the simulator's debug commands and the watch's step tables, calls notice_*.
 * GUI thread only.
 */

#ifndef JANUS_WM_NOTICE_H
#define JANUS_WM_NOTICE_H

/* How long a notice stays, in ms, from when it is shown or replaced */
#define NOTICE_MS 1200
/* The longest text, in bytes with its NUL */
#define NOTICE_TEXT 64

/* Follow the screen's state, once the data center and the GUI are up; again does nothing. */
void notice_start(void);

/*
 * Show text, a "@key" of the system's language packs or another template of gui/text.h, copied:
 * at once if its page is staged, else as soon as the resource worker has staged it, and for
 * NOTICE_MS from then. One shown or waiting takes the new text and starts its NOTICE_MS again.
 * Returns 0, or -1 for no text, one of NOTICE_TEXT bytes or more, or a screen that is not on, and
 * then nothing changes. A template that does not compile is -1 too when a notice is shown, which
 * it then ends; when none is, it is found once the page is staged, logged "notice: unavailable",
 * and no notice comes.
 */
int notice_show(const char *text);

/* Remove the notice, shown or waiting, and release its page; none, nothing. */
void notice_hide(void);

#endif
