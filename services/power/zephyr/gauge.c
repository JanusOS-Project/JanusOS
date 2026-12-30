// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The power service's backend, see power_hw.h: Zephyr's fuel_gauge and charger interfaces, on
 * the devicetree's aliases fuel-gauge0 and charger0. Any gauge and charger with a Zephyr
 * driver do: the simulator's fakes, a gauge of an ADC and a battery curve
 * (zephyr,fuel-gauge-composite) on the watch.
 *
 * The voltage is the average of CONFIG_JANUS_POWER_SAMPLES readings, the highest and lowest
 * dropped. With a battery curve of the gauge's (its ocv-capacity-table-0), the charge is the
 * curve's at that voltage, rather than the gauge's at its own single reading; and while it is
 * charged, the curve of its ocv-charging-capacity-table-0 if it has one: the cell reads higher
 * on the charger.
 */
#include "power/power_hw.h"
#ifdef CONFIG_JANUS_POWER_MONITOR
#include "trace/power.h"
#endif

#include "datacenter/topics/power.h"
#include "osal/log.h"
#include "power/latency.h"

#include <zephyr/device.h>
#include <zephyr/pm/device_runtime.h>
#include <zephyr/pm/policy.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/charger.h>
#include <zephyr/drivers/fuel_gauge.h>
#include <zephyr/drivers/sensor/battery.h>

#include <limits.h>

LOG_MODULE_DECLARE(svc_power, CONFIG_JANUS_SVC_POWER_LOG_LEVEL);

#if !DT_HAS_ALIAS(fuel_gauge0)
#error "the power service needs a fuel gauge: alias fuel-gauge0 in the devicetree"
#endif

static const struct device *const s_gauge = DEVICE_DT_GET(DT_ALIAS(fuel_gauge0));
/* NULL without one, or when it is not ready */
#if DT_HAS_ALIAS(charger0)
static const struct device *s_charger = DEVICE_DT_GET(DT_ALIAS(charger0));
#else
static const struct device *s_charger;
#endif

static void (*s_changed)(void);

#define GAUGE_NODE DT_ALIAS(fuel_gauge0)

#if DT_NODE_HAS_PROP(GAUGE_NODE, ocv_capacity_table_0)
static const int32_t s_curve[] = BATTERY_OCV_TABLE_DT_GET(GAUGE_NODE, ocv_capacity_table_0);
#define HAS_CURVE 1
#else
#define HAS_CURVE 0
#endif

#if HAS_CURVE && DT_NODE_HAS_PROP(GAUGE_NODE, ocv_charging_capacity_table_0)
static const int32_t s_charging_curve[] =
	BATTERY_OCV_TABLE_DT_GET(GAUGE_NODE, ocv_charging_capacity_table_0);
BUILD_ASSERT(ARRAY_SIZE(s_charging_curve) == BATTERY_OCV_TABLE_LEN,
	     "ocv-charging-capacity-table-0 is not of BATTERY_OCV_TABLE_LEN voltages");
#define HAS_CHARGING_CURVE 1
#else
#define HAS_CHARGING_CURVE 0
#endif

/* The voltage, CONFIG_JANUS_POWER_SAMPLES readings averaged; 0, or -1 if one does not read */
static int average_voltage(int32_t *uv)
{
	int64_t sum = 0;
	int32_t lo = INT32_MAX, hi = INT32_MIN;
	int n = CONFIG_JANUS_POWER_SAMPLES;
	union fuel_gauge_prop_val v;

	for (int i = 0; i < n; i++) {
		if (fuel_gauge_get_prop(s_gauge, FUEL_GAUGE_VOLTAGE_UV, &v) != 0)
			return -1;
		sum += v.voltage_uv;
		lo = MIN(lo, v.voltage_uv);
		hi = MAX(hi, v.voltage_uv);
	}
	if (n >= 3) {
		sum -= (int64_t)lo + hi;
		n -= 2;
	}
	*uv = (int32_t)(sum / n);
	return 0;
}

/* The charger's notifiers have no argument for us: both just pass the news on */
static void on_status(enum charger_status status)
{
	ARG_UNUSED(status);
	s_changed();
}

static void on_online(enum charger_online online)
{
	ARG_UNUSED(online);
	s_changed();
}

int power_hw_charge_ma(unsigned int ma)
{
	const union charger_propval v = { .const_charge_current_ua = ma * 1000u };

	if (s_charger == NULL)
		return -1;
	return charger_set_prop(s_charger, CHARGER_PROP_CONSTANT_CHARGE_CURRENT_UA, &v) ? -1 : 0;
}

int power_hw_init(void (*changed)(void))
{
	union charger_propval v;

	if (!device_is_ready(s_gauge)) {
		LOG_ERR("fuel gauge %s not ready", s_gauge->name);
		return -1;
	}
	if (s_charger == NULL)
		return 0;
	if (!device_is_ready(s_charger)) {
		LOG_ERR("charger %s not ready, going by the gauge", s_charger->name);
		s_charger = NULL;
		return 0;
	}
	/* Before the notifiers: one may come at once */
	s_changed = changed;
	/* A charger that cannot tell is still read at every sample */
	v.status_notification = on_status;
	charger_set_prop(s_charger, CHARGER_PROP_STATUS_NOTIFICATION, &v);
	v.online_notification = on_online;
	charger_set_prop(s_charger, CHARGER_PROP_ONLINE_NOTIFICATION, &v);
	return 0;
}

/*
 * Report online status independently from current flow. A stopped
 * charger uses the discharge voltage curve even with external power.
 * Return -1 if a current reading should be tried instead.
 */
static int charger_charge(struct power_sample *s)
{
	union charger_propval online, status;

	if (charger_get_prop(s_charger, CHARGER_PROP_ONLINE, &online) != 0)
		return -1;
	if (online.online == CHARGER_ONLINE_OFFLINE)
		s->supply = DC_SUPPLY_BATTERY;
	else if (online.online == CHARGER_ONLINE_FIXED ||
		 online.online == CHARGER_ONLINE_PROGRAMMABLE)
		s->supply = DC_SUPPLY_EXTERNAL;
#ifdef CONFIG_JANUS_POWER_MONITOR
	if (online.online == CHARGER_ONLINE_OFFLINE)
		s->quality |= PMON_ONLINE | PMON_CHARGE;
	else if (online.online == CHARGER_ONLINE_FIXED ||
		 online.online == CHARGER_ONLINE_PROGRAMMABLE)
		s->quality |= PMON_ONLINE | PMON_PLUGGED;
#endif
	if (online.online == CHARGER_ONLINE_OFFLINE)
		return DC_CHARGE_NONE;
	if (charger_get_prop(s_charger, CHARGER_PROP_STATUS, &status) != 0)
		return -1;
#ifdef CONFIG_JANUS_POWER_MONITOR
	if (status.status != CHARGER_STATUS_UNKNOWN)
		s->quality |= PMON_CHARGE;
#endif
	switch (status.status) {
	case CHARGER_STATUS_FULL:
		return DC_CHARGE_FULL;
	case CHARGER_STATUS_NOT_CHARGING:
	case CHARGER_STATUS_DISCHARGING:
		return DC_CHARGE_NONE;
	case CHARGER_STATUS_CHARGING:
		return DC_CHARGE_CHARGING;
	default:
		return -1;
	}
}

static int read_sample(struct power_sample *s)
{
	union fuel_gauge_prop_val soc, ua;
	int32_t uv;
	int charge = -1;

	s->supply = DC_SUPPLY_UNKNOWN;
	if (average_voltage(&uv) != 0)
		return -1;
#ifdef CONFIG_JANUS_POWER_MONITOR
	s->quality = PMON_VOLTAGE;
#endif
	if (s_charger != NULL)
		charge = charger_charge(s);
	if (charge < 0) {
		if (fuel_gauge_get_prop(s_gauge, FUEL_GAUGE_CURRENT_UA, &ua) != 0)
			charge = DC_CHARGE_UNKNOWN;
		else
			charge = ua.current_ua > 0 ? DC_CHARGE_CHARGING : DC_CHARGE_NONE;
	}
#if HAS_CURVE
	{
		const int32_t *curve = s_curve;

#if HAS_CHARGING_CURVE
		if (charge == DC_CHARGE_CHARGING || charge == DC_CHARGE_FULL)
			curve = s_charging_curve;
#endif
		soc.relative_state_of_charge_pct = battery_soc_lookup(curve, uv) / 1000;
	}
#else
	if (fuel_gauge_get_prop(s_gauge, FUEL_GAUGE_RELATIVE_STATE_OF_CHARGE_PCT, &soc) != 0)
		return -1;
#endif
	s->percent = soc.relative_state_of_charge_pct > 100 ? 100 :
							      soc.relative_state_of_charge_pct;
	s->charge = (uint8_t)charge;
	s->millivolts = uv <= 0 ? 0 : (uint16_t)(uv / 1000);
	return 0;
}

/* One reference per batch, including conversion failures. The gauge
 * and its providers own the ADC and any switchable divider supply. */
int power_hw_read(struct power_sample *s)
{
	struct pm_policy_latency_request request;
	int rc = -1;

	/* Include provider startup. A slow reference and conversion burst
	 * can otherwise monopolize the service queue across a wake. */
	pm_policy_latency_request_add(&request, POWER_GAUGE_LATENCY_US);
	if (pm_device_runtime_get(s_gauge) == 0) {
		rc = read_sample(s);
		if (pm_device_runtime_put(s_gauge) < 0)
			rc = -1;
	}
	pm_policy_latency_request_remove(&request);
	return rc;
}
