// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Keep hardware reconfiguration separate from supervisor deadlines.
 */

#include "wdog_device.h"

#if HAS_WDT
#include <zephyr/device.h>
#include <zephyr/drivers/watchdog.h>
#include <zephyr/logging/log.h>

#include <errno.h>

LOG_MODULE_DECLARE(watchdog, CONFIG_JANUS_WATCHDOG_LOG_LEVEL);

#define WDT_DEV	  DEVICE_DT_GET(DT_ALIAS(watchdog0))
#define ACTIVE_MS CONFIG_JANUS_WDT_TIMEOUT_MS

BUILD_ASSERT(!WDT_IDLE_MS || WDT_IDLE_MS > ACTIVE_MS);

static int channel;
static uint32_t timeout;
static uint8_t options;

/* Use the same supported options for every reinstall. No logging or
 * sleeping between removing a running timeout and starting its replacement. */
static int install(uint32_t ms)
{
	const struct wdt_timeout_cfg cfg = {
		.window.max = ms,
		.flags = WDT_FLAG_RESET_SOC,
	};
	int id = wdt_install_timeout(WDT_DEV, &cfg);
	int rc;

	if (id < 0)
		return id;
	rc = wdt_setup(WDT_DEV, options);
	if (rc == -ENOTSUP && options != 0) {
		options = 0;
		rc = wdt_setup(WDT_DEV, options);
	}
	if (rc == 0) {
		channel = id;
		timeout = ms;
	}
	return rc;
}

bool osalz_wdt_start(void)
{
	int rc;

	if (!device_is_ready(WDT_DEV))
		return false;
	/* Take over a running loader watchdog before installing our limit. */
	(void)wdt_disable(WDT_DEV);
	options = WDT_OPT_PAUSE_HALTED_BY_DBG;
	rc = install(ACTIVE_MS);
	if (rc != 0) {
		LOG_ERR("cannot start watchdog (%d)", rc);
		return false;
	}
	LOG_INF("on, %u ms", (unsigned int)timeout);
	return true;
}

uint32_t osalz_wdt_update(bool idle)
{
#if WDT_IDLE_MS > 0
	uint32_t target = idle ? WDT_IDLE_MS : ACTIVE_MS;

	if (target != timeout) {
		if (wdt_disable(WDT_DEV) == 0) {
			timeout = 0;
			if (install(target) == 0)
				return timeout;

			/* A driver can leave a partial configuration behind. */
			(void)wdt_disable(WDT_DEV);
			return install(ACTIVE_MS) == 0 ? timeout : 0;
		}
		/* A refused change is safe only with the short timer
		 * still running and able to accept another feed. */
		if (timeout != ACTIVE_MS)
			return 0;
	}
#else
	ARG_UNUSED(idle);
#endif
	return wdt_feed(WDT_DEV, channel) == 0 ? timeout : 0;
}
#endif
