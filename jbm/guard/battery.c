// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * JBM's rule on power, see battery.h.
 */
#include "jbm/guard/battery.h"

#include "janus/drivers/charger_eta4662.h"

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/charger.h>
#include <zephyr/drivers/fuel_gauge.h>
#include <zephyr/logging/log.h>

#include <errno.h>

LOG_MODULE_DECLARE(jbm, CONFIG_JBM_LOG_LEVEL);

static const struct device *const s_gauge = DEVICE_DT_GET(DT_ALIAS(fuel_gauge0));
static const struct device *const s_charger = DEVICE_DT_GET(DT_ALIAS(charger0));

bool power_charger_online(void)
{
	union charger_propval online;

	return device_is_ready(s_charger) &&
	       charger_get_prop(s_charger, CHARGER_PROP_ONLINE, &online) == 0 &&
	       online.online != CHARGER_ONLINE_OFFLINE;
}

int power_charger_set_up(void)
{
	return eta4662_set_up(s_charger);
}

int power_charge_ma(unsigned int ma)
{
	const union charger_propval v = { .const_charge_current_ua = ma * 1000u };

	if (!device_is_ready(s_charger))
		return -ENODEV;
	return charger_set_prop(s_charger, CHARGER_PROP_CONSTANT_CHARGE_CURRENT_UA, &v);
}

/*
 * The charge as the gauge has it from the cell's voltage, printed with the voltage and the
 * charger's state each time either changes, to be checked against a meter
 */
int power_battery(int *pct, bool *plugged)
{
	static int last = -1, last_status = -1;
	union fuel_gauge_prop_val soc, uv;
	union charger_propval status;
	int rc;

	*plugged = false;
	if (!device_is_ready(s_gauge))
		return -ENODEV;
	rc = fuel_gauge_get_prop(s_gauge, FUEL_GAUGE_RELATIVE_STATE_OF_CHARGE_PCT, &soc);
	if (rc != 0)
		return rc;
	*pct = soc.relative_state_of_charge_pct;
	if (!device_is_ready(s_charger) ||
	    charger_get_prop(s_charger, CHARGER_PROP_STATUS, &status) != 0)
		status.status = CHARGER_STATUS_UNKNOWN;
	*plugged = power_charger_online();
	if (*pct != last || (int)status.status != last_status) {
		if (fuel_gauge_get_prop(s_gauge, FUEL_GAUGE_VOLTAGE_UV, &uv) == 0)
			LOG_INF("battery %d mV, %d%%, charger status %d", uv.voltage_uv / 1000,
				*pct, status.status);
		last = *pct;
		last_status = status.status;
	}
	return 0;
}

bool power_ok(int *pct, bool *plugged)
{
	*pct = -1;
	*plugged = false;
	if (power_battery(pct, plugged) != 0)
		*pct = -1;
	/* A bench supply on the battery's pads: as on the charger */
	*plugged = *plugged || IS_ENABLED(CONFIG_JANUS_BENCH_SUPPLY);
	return *plugged && *pct >= CONFIG_JBM_BATTERY_MIN;
}
