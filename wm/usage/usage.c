// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Tell the power diary what is in front and when the crown is used, see usage.h.
 */
#ifdef CONFIG_JANUS_USAGE
#include "usage.h"

#include "osal/osal.h"
#include "trace/usage.h"
#include "wm/app_manager.h"
#include "wm/navigation.h"
#include "wm/root.h"

/* A detent this long after the last one is the start of another turn */
#define TURN_GAP_MS 500

/* The app in front, launched or on the strip; without one, the system view there */
static const char *front(void)
{
	const struct am_app *app = am_foreground();
	const char *page;

	if (app)
		return am_desc(app)->name;
	if (nav_menu_entered())
		return "launcher";
	page = root_current();
	return page ? page : "face";
}

void wm_usage_poll(void)
{
	static const char *told;
	const char *now = front();

	/* The names stay where they are, so only a new one is looked at */
	if (now == told)
		return;
	told = now;
	usage_front(now);
}

void wm_usage_input(const struct wm_input *ev)
{
	static uint32_t turned;
	uint32_t now = osal_time_ms();

	/* The port counts the side key as it goes down, whatever comes of it */
	if (ev->kind == WM_INPUT_SIDE_PRESS)
		return;
	if (ev->kind == WM_INPUT_CROWN_PRESS || now - turned >= TURN_GAP_MS)
		usage_input();
	if (ev->kind == WM_INPUT_CROWN_TURN)
		turned = now;
}
#endif
