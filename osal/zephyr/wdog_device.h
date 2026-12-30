/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Private watchdog device operations.
 */

#ifndef OSAL_ZEPHYR_WDOG_DEVICE_H
#define OSAL_ZEPHYR_WDOG_DEVICE_H

#include <stdbool.h>
#include <stdint.h>
#include <zephyr/devicetree.h>
#include <zephyr/sys/util.h>

#define HAS_WDT	    (IS_ENABLED(CONFIG_WATCHDOG) && DT_NODE_HAS_STATUS_OKAY(DT_ALIAS(watchdog0)))
#define WDT_IDLE_MS CONFIG_JANUS_WDT_IDLE_TIMEOUT_MS

#if HAS_WDT
/* Boot initializes the device once. Only the supervisor owns it afterwards. */
bool osalz_wdt_start(void);
/* Feed or reinstall. Return the actual timeout, or zero if protection was lost. */
uint32_t osalz_wdt_update(bool idle);
#endif
#endif
