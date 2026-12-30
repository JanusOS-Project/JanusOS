// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Janus Boot Manager: the program the phone's web page puts on the watch, through the watch's own
 * update, to replace its firmware with JanusOS, and which then starts JanusOS on every boot.
 * main() starts the watchdog and the log RAM, and hands over to the start (jbm/start/start.h),
 * whose thread starts JanusOS without a word when nothing is wrong. Only when it has something
 * to show does it start the gui thread, the only one that calls LVGL (jbm/front/).
 *
 * It shares ports/ with JanusOS for the simulator's screens and scripts, through the same
 * calls (ports/port.h): the ports call main_ui_start(), main_gui_loop() and main_gui_step()
 * (jbm/front/gui.c), and sim_cmd() of their scripts, which are JBM's own here.
 */
#include "jbm/start/start.h"

#include "jbm_version.h"
#include "logram/logram.h"
#include "osal/osal.h"
#include "port.h"

#include <zephyr/drivers/hwinfo.h>
#include <zephyr/logging/log.h>

LOG_MODULE_DECLARE(jbm, CONFIG_JBM_LOG_LEVEL);

int main(void)
{
	uint32_t cause = 0;
	int rc;

	/* Before the log RAM's start, which clears it for the next start (logram/crash.c) */
	(void)hwinfo_get_reset_cause(&cause);

	/*
	 * First: a hang anywhere from here on resets the board (osal/wdog.h). A port may have
	 * started the board's watchdog before, for a hang in a driver's start
	 */
	(void)osal_wdog_start();
	logram_start("Janus Boot Manager " JBM_VERSION_FULL);
	osal_kernel_init();
	LOG_INF("Janus Boot Manager %s", JBM_VERSION_FULL);
	if (IS_ENABLED(CONFIG_JANUS_BENCH_SUPPLY))
		LOG_WRN("built for a bench supply: taken as on the charger");
	start_power_on(cause);
	if (port_init() != 0) {
		port_exit(1);
		return 1;
	}
	rc = start_begin();
	if (rc != 0) {
		LOG_ERR("cannot start (%d)", rc);
		port_exit(1);
		return 1;
	}
	osal_kernel_start();
	return 0;
}
