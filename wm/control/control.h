/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The control center (docs/architecture/control-center.md). control.c has the screen it is on, the
 * ground, the motions and the layers; each of its pages is a file of its own that knows what it
 * shows. On the GUI thread.
 */
#ifndef JANUS_WM_CONTROL_H
#define JANUS_WM_CONTROL_H

#include "lvgl.h"

#include <stdbool.h>

/* The side key opens the center from here on. Its pages are built while nothing else goes on. */
void control_start(void);

/* Have what is missing of the pages built, now and then while the GUI runs. */
void control_poll(void);

/* A page of the center: a component of assets/system/control/ over the blurred ground */
struct control_page {
	/* The component's name and file, and the name of its layer */
	const char *name, *xml;
	/*
	 * It is built, and built again after a change of the language or of its file: finds its
	 * widgets and gives them their callbacks. Returns 0, or -1 if the page is not as expected
	 */
	int (*built)(lv_obj_t *view);
	/* About to be shown, with what there is to show now. Returns 0, or -1 if it cannot be */
	int (*show)(void);
	/* On its way out, whatever ends it: what it asked for goes back. Once for each show() */
	void (*hide)(void);
	/* For a page that is there to be looked at: the screen stays lit, and any press ends it */
	bool lit;
};

extern const struct control_page control_home, control_quiet, control_light, control_brightness;

/* Have a page slide in over the buttons. Nothing while another motion or page is there. */
void control_go(const struct control_page *page);

/* Have the buttons slide back over the page there is. */
void control_back(void);

/*
 * Open that application behind the center, which then closes over it. The center stays until its
 * page is there. If that does not come, a notice says so, and all is as it was.
 */
void control_launch(const char *app);

/*
 * Have the button of Settings lit, as what it opens comes, with an icon that breathes while there
 * is something to wait for; or as it was.
 */
void control_lit(bool lit, bool waits);

/* Whether the center is there and at rest, with its buttons or a page. */
bool control_shown(void);

/*
 * Whether a tap on the center or on a page of it counts. One that taps may have pulled either along
 * by a few px: that is over then.
 */
bool control_takes(void);

/* Turn Do Not Disturb on that way, an enum dc_quiet_choice, or off: its button shows it at once. */
void control_quiet_set(unsigned choice);

#endif /* JANUS_WM_CONTROL_H */
