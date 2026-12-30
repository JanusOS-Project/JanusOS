// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * wm tests, without a touch panel: no pointer input device, so there are no drags, and the
 * window management goes on all the same, as the firmware starts it.
 */
#include "harness.h"

#include "apps/apps.h"
#include "wm/app_manager.h"
#include "wm/navigation.h"
#include "wm/layer.h"
#include "wm/page_manager.h"
#include "wm/root.h"

#include <zephyr/sys/util.h>

#include <stddef.h>
#include <string.h>

static const struct root_entry s_strip[] = {
	ROOT_SYS(&test_sys_page), ROOT_APP("hello0"), ROOT_APP("hello1"),
	ROOT_APP("hello2"),	  ROOT_APP("hello3"),
};

void test_no_touch(void)
{
	lv_obj_t *sys;

	CHECK(lv_indev_get_next(NULL) == NULL);
	CHECK_EQ(layer_init(), 0);
	CHECK_EQ(am_init(apps_catalog()->items, apps_catalog()->count), 0);
	CHECK_EQ(pm_init(), 0);
	CHECK_EQ(nav_start(s_strip, ARRAY_SIZE(s_strip), 0), 0);

	/* The system page in the middle, its page shown, no app in front, hello0's page beside */
	CHECK(root_current() == NULL);
	CHECK(am_foreground() == NULL);
	CHECK_EQ(am_state(am_find("hello0")), AM_NOT_RUNNING);
	sys = root_host(0);
	CHECK(sys != NULL && !lv_obj_is_hidden(sys));
	CHECK_EQ(test_sys_created, 1);
	CHECK(root_host(1) == NULL);
	for (int i = 0; i < 100 && !root_host(1); i++)
		run_for(5);
	CHECK(root_host(1) != NULL);
	CHECK(layer_top() != NULL && strcmp(layer_top()->name, "root") == 0);
}
