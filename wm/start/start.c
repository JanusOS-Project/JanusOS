// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Window management started in one go, see wm/wm.h.
 */
#include "wm/wm.h"
#include "gui/face.h"
#include "gui/gui.h"
#include "gui/still.h"
#include "../need/need.h"
#include "../overlay/alert.h"
#include "../control/control.h"
#include "../overlay/battery.h"
#include "../overlay/notice.h"
#include "../overlay/phone.h"
#include "../usage/usage.h"

#include "apps/apps.h"
#include "osal/log.h"
#include "wm/app_manager.h"
#include "wm/navigation.h"
#include "wm/face.h"
#include "wm/launcher.h"
#include "wm/layer.h"
#include "wm/page_manager.h"

LOG_MODULE_DECLARE(wm, CONFIG_JANUS_WM_LOG_LEVEL);

static void warm_faces(void *unused)
{
	(void)unused;
	face_check_background(true);
}

static int initialize(void)
{
	if (am_init(apps_catalog()->items, apps_catalog()->count) != 0) {
		LOG_ERR("cannot start the app manager");
		return WM_START_FAILED;
	}
	if (pm_init() != 0) {
		LOG_ERR("cannot start the page manager");
		return WM_START_FAILED;
	}
	if (layer_init() != 0) {
		LOG_ERR("cannot start the layers");
		return WM_START_FAILED;
	}
	if (face_init() != 0) {
		LOG_ERR("cannot start the watch face");
		return WM_START_FAILED;
	}
	need_start();
	return 0;
}

int wm_start(const struct root_entry *strip, size_t n)
{
	static bool initialized;
	int rc;

	if (!initialized) {
		if (initialize())
			return WM_START_FAILED;
		initialized = true;
	}
	if (!gui_face_boot_ready())
		return WM_STARTING;
	rc = nav_start(strip, n, 0);
	gui_face_boot_release();
	if (rc)
		return WM_ROOT_FAILED;
	battery_start();
	notice_start();
	phone_panel_start();
	alert_start();
	launcher_prepare();
	control_start();
	if (gui_after_frame(warm_faces, NULL))
		warm_faces(NULL);
	return WM_STARTED;
}

void wm_poll(void)
{
	static uint32_t last;

	wm_usage_poll();
	if (lv_tick_elaps(last) < 40)
		return;
	last = lv_tick_get();
	picker_trim();
	gui_still_trim();
	phone_panel_poll();
	battery_poll();
	alert_poll();
	control_poll();
	if (am_take_pressure_eviction())
		launcher_reclaim();
	/* An exited launch is dismissed as a press on it would be: by the menu. */
	if (launcher_animating()) {
		(void)nav_poll();
		return;
	}
	if (nav_poll())
		nav_menu_back();
	else
		nav_follow();
}
