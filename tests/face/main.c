// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Watch face engine tests. The runner is the gui thread, which alone calls LVGL; it runs the
 * gui's turns itself with gui_step(). The display renders into a buffer in memory and shows
 * nothing. The faces are the test's own, in its /sys, sys/faces/.
 *
 * Built as janus.face.stored, with the services, the storage starts before the scheduler, as in
 * the firmware, on the port's flash with /user erased first, and only the stored tests run.
 */
#include "harness.h"

#include "gui/gui.h"
#include "gui/face.h"

#include "datacenter/topics/topics.h"
#include "lvgl.h"

#ifdef TEST_FACE_STORED
#include "storage/storage.h"

#include <zephyr/storage/flash_map.h>
#endif

#include <stdlib.h>

#define W     240
#define H     240
#define LINES 24

int test_failures;

static uint16_t s_buf[W * LINES];

static void flush(lv_display_t *disp, const lv_area_t *area, uint8_t *px)
{
	LV_UNUSED(area);
	LV_UNUSED(px);
	lv_display_flush_ready(disp);
}

static lv_display_t *display_create(void)
{
	lv_display_t *disp = lv_display_create(W, H);

	lv_display_set_color_format(disp, LV_COLOR_FORMAT_RGB565);
	lv_display_set_buffers(disp, s_buf, NULL, sizeof(s_buf), LV_DISPLAY_RENDER_MODE_PARTIAL);
	lv_display_set_flush_cb(disp, flush);
	return disp;
}

static void run(const char *name, void (*fn)(void))
{
	int before = test_failures;

	fn();
	printf("%s - %s\n", test_failures == before ? "ok" : "not ok", name);
}

static void runner(void *arg)
{
	(void)arg;
	if (gui_face_prepare_settings() != 0) {
		printf("cannot load face settings at boot\n");
		exit(1);
	}
	lv_init();
	lv_tick_set_cb(osal_time_ms);
	lv_delay_set_cb(osal_sleep_ms);
	if (gui_init(display_create()) != 0) {
		printf("cannot start the gui\n");
		exit(1);
	}

#ifdef TEST_FACE_STORED
	run("stored", test_stored);
#else
	run("face", test_face);
#endif

	printf("%d failure(s)\n", test_failures);
	exit(test_failures == 0 ? 0 : 1);
}

#ifdef TEST_FACE_STORED
/* An empty /user: in simulated flash */
static int erase_user(void)
{
	const struct flash_area *fa;
	int rc;

	if (flash_area_open(PARTITION_ID(user_partition), &fa) != 0)
		return -1;
	rc = flash_area_erase(fa, 0, fa->fa_size);
	flash_area_close(fa);
	return rc;
}
#endif

int main(void)
{
	osal_kernel_init();
	if (dc_init(dc_topics, dc_topic_count) != DC_OK) {
		printf("cannot start the data center\n");
		return 1;
	}
#ifdef TEST_FACE_STORED
	/* After dc_init(), as in services_start(): the storage publishes system/storage */
	if (erase_user() != 0 || storage_start(false) != STO_OK) {
		printf("cannot start the storage\n");
		return 1;
	}
#endif
	if (osal_thread_create("runner", runner, NULL, STACK_SIZE, RUNNER_PRIO) == NULL) {
		printf("cannot create the runner thread\n");
		return 1;
	}
	osal_kernel_start();
	return 1;
}
