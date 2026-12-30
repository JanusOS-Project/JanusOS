// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Apply the RC profile at the radio boot boundary.
 */

#include "trace/power.h"
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <soc.h>

LOG_MODULE_DECLARE(port, CONFIG_JANUS_PORT_LOG_LEVEL);

/* Boot-time callback in the pinned controller, before ROM configuration.
 * The board chooses the advance. The SoC owns the RAM layout and access. */
void lcpu_nvds_config(void);

void lcpu_nvds_config(void)
{
	const unsigned advance_us = IS_ENABLED(CONFIG_JANUS_CONTROLLER_SLEEP) ? 4500 : 0;
	struct sf32lb52x_lcpu_sleep profile;
	int rc = sf32lb52x_lcpu_sleep_prepare(
		advance_us, IS_ENABLED(CONFIG_JANUS_CONTROLLER_EXTENDED), &profile);

#ifdef CONFIG_JANUS_POWER_STATS
	pmon_controller(profile.revision, profile.crystal, profile.valid, advance_us && !rc,
			profile.advance_us, profile.extended);
#endif
#ifdef CONFIG_JANUS_STANDBY_AUDIT
	LOG_INF("controller rev=%u xtal=%u valid=%u profile=%u advance=%d/%d extended=%d/%d rc=%d",
		profile.revision, profile.crystal, profile.valid, advance_us && !rc,
		profile.initial_advance_us, profile.advance_us, profile.initial_extended,
		profile.extended, rc);
#endif
	if (advance_us && rc)
		LOG_WRN("controller sleep profile unavailable (%d)", rc);
}
