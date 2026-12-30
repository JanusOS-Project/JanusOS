// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Restarting the watch, see restart.h.
 */
#include "jbm/guard/restart.h"

#include <zephyr/logging/log.h>
#include <zephyr/logging/log_ctrl.h>
#include <zephyr/sys/reboot.h>

LOG_MODULE_DECLARE(jbm, CONFIG_JBM_LOG_LEVEL);

void power_restart(void)
{
	LOG_INF("the watch restarts");
	LOG_PANIC();
	sys_reboot(SYS_REBOOT_COLD);
}
