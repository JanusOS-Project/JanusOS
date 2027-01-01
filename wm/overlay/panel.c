// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * What the panels that come by themselves have in common.
 */

#include "panel.h"

#include "datacenter/topics/haptics.h"
#include "datacenter/topics/system.h"
#include "gui/gui.h"
#include "osal/time.h"
#include "wm/launcher.h"
#include "wm/layer.h"

#include <string.h>

bool panel_lit(void)
{
	struct dc_system_screen screen;

	return dc_read(&dc_system_screen, &screen, sizeof(screen)) == DC_OK &&
	       screen.state == DC_SCREEN_ON;
}

bool panel_occupied(void)
{
	const struct layer *top = layer_top();

	return !top || top->keep_visible || layer_modal() || launcher_animating() ||
	       gui_frame_busy() || gui_pressed();
}

void panel_vibrate(const char *pattern)
{
	struct dc_haptics_play play = { .at_ms = osal_time_ms() };

	strncpy(play.pattern, pattern, sizeof(play.pattern) - 1);
	(void)dc_call(&dc_haptics_play, &play, sizeof(play), NULL, NULL, NULL, DC_NO_TIMEOUT, NULL);
}
