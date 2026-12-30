// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The charger's current as the screen goes on and off, see screen_power.h.
 */
#include "jbm/front/screen_power.h"

#include "jbm/guard/battery.h"
#include "osal/log.h"

LOG_MODULE_DECLARE(jbm, CONFIG_JBM_LOG_LEVEL);

/* Little with the screen on, which warms the watch too */
#define SCREEN_ON_MA  8
#define SCREEN_OFF_MA 96

static bool s_screen_on;

void power_screen(bool on)
{
	unsigned int ma = on ? SCREEN_ON_MA : SCREEN_OFF_MA;
	int rc;

	s_screen_on = on;
	rc = power_charge_ma(ma);
	if (rc != 0)
		LOG_WRN("charge current not set to %u mA (%d)", ma, rc);
	else
		LOG_INF("charge current set to %u mA, the screen %s", ma, on ? "on" : "off");
}

bool screen_power_on(void)
{
	return s_screen_on;
}
