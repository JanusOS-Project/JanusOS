// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The gui thread, the only one that calls LVGL, started once the start has something to show
 * (ui_thread_start()); and the calls the ports make of it (ports/port.h), the same as JanusOS's:
 * main_ui_start(), main_gui_loop() and main_gui_step().
 */
#include "jbm/front/ui.h"

#include "osal/log.h"
#include "osal/osal.h"
#include "port.h"

#include <errno.h>

LOG_MODULE_DECLARE(jbm, CONFIG_JBM_LOG_LEVEL);

#define GUI_THREAD_STACK_SIZE (8 * 1024)
#define GUI_THREAD_PRIORITY   16

static osal_sem_t s_wake;

void main_ui_start(lv_display_t *disp)
{
	ui_start(disp);
}

uint32_t main_gui_step(void)
{
	return lv_timer_handler();
}

void main_gui_loop(void (*poll)(void), uint32_t max_sleep_ms)
{
	/* Every turn of the loop checks in: the UI going on keeps the watchdog fed */
	(void)osal_wdog_watch();
	for (;;) {
		uint32_t idle;

		osal_wdog_feed();
		if (poll)
			poll();
		idle = main_gui_step();
		/* LV_NO_TIMER_READY, when no timer is running, is the largest value there is */
		if (idle > max_sleep_ms)
			idle = max_sleep_ms;
		else if (idle == 0)
			idle = 1;
		osal_sem_wait(s_wake, idle);
	}
}

static void gui_thread_entry(void *param)
{
	(void)param;
	lv_init();
	lv_tick_set_cb(osal_time_ms);
	lv_delay_set_cb(osal_sleep_ms);
	port_exit(port_gui());
}

int ui_thread_start(void)
{
	s_wake = osal_sem_create(0, 1);
	if (s_wake == NULL ||
	    osal_thread_create("gui", gui_thread_entry, NULL, GUI_THREAD_STACK_SIZE,
			       GUI_THREAD_PRIORITY) == NULL) {
		LOG_ERR("cannot create the gui thread");
		return -ENOMEM;
	}
	return 0;
}
