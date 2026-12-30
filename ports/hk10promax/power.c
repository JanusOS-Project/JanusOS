// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Coordinate Zephyr idle policy with display and board transitions.
 */

#include "../power.h"
#include "../cpu_freq.h"
#include "pm/audit.h"
#include "pm/idle.h"
#include "osal/irq.h"
#include "power/latency.h"
#include "pm/edges.h"
#include "pm/retention.h"
#include "trace/power.h"
#include "trace/usage.h"

#include <zephyr/drivers/clock_control/sf32lb.h>
#include <zephyr/drivers/rtc.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/pm/pm.h>
#include <zephyr/pm/policy.h>
#include <soc.h>

#ifdef CONFIG_JANUS_TIMER_IDLE
LOG_MODULE_DECLARE(port, CONFIG_JANUS_PORT_LOG_LEVEL);

#ifndef CONFIG_JANUS_CPU_GOVERNOR
static struct pm_policy_latency_request display;
#endif
static bool visible;

#ifdef CONFIG_JANUS_POWER_STATS
static void monitor_clocks(void)
{
	uint16_t trims = 0;
	uint8_t step = 0;

#ifdef CONFIG_SF32LB52X_DEEP_SLEEP
	trims = sf32lb_rcc_sleep_trims();
	step = sf32lb_pm_supply_step();
#endif
	pmon_clock_begin(sys_clock_hw_cycles_per_sec(), trims, step,
			 IS_ENABLED(CONFIG_SF32LB52X_RETAIN_D1));
}
#endif

#ifdef CONFIG_JANUS_USAGE
/* A flag of the wake says more than the interrupt pending after it, which may be a later one */
static void name_waker(const struct sf32lb_wake *w)
{
	const char *device = NULL;

	if (w->expired + (w->pins != 0) + w->lp_wake > 1) {
		usage_woken(USAGE_BY_SEVERAL, NULL);
		return;
	}
	if (w->expired && !w->limited) {
		usage_woken(USAGE_BY_DEADLINE, NULL);
		return;
	}
	/* An alarm before the deadline is another look at what refused deep sleep */
	if (w->expired && !board_idle_awaits_radio()) {
		usage_woken(USAGE_BY_TICK, NULL);
		return;
	}
	if (w->lp_wake || w->expired)
		device = "bluetooth";
	else if (w->pins)
		device = wake_pin_device(w->pins);
	else if (w->vector >= 16)
		device = osal_irq_device(w->vector - 16);
	if (device != NULL)
		usage_woken(USAGE_BY_DEVICE, device);
}
#endif

static void resumed(enum pm_state state)
{
	const struct sf32lb_wake *w = sf32lb_pm_wake();

	pm_audit_wake(w);
	board_idle_observe(state, w);
#if defined(CONFIG_JANUS_POWER_STATS) && defined(CONFIG_SF32LB52X_DEEP_SLEEP)
	if (state == PM_STATE_SUSPEND_TO_IDLE)
		pm_verify(w);
	if (w->declined)
		pmon_declined(w->declined);
#endif
#ifdef CONFIG_JANUS_POWER_STATS
	if (w->entered) {
		pmon_radio(w->lp_active, w->hp_request, w->lp_request, w->lp_wake);
#ifdef CONFIG_JANUS_USAGE
		name_waker(w);
#endif
		pmon_residency(w->deep ? PMON_DEEP : PMON_IDLE, w->idle_us, w->vector);
	} else
		pmon_blocked(PMON_PENDING);
#endif
	wake_edges_replay(w);
}

static struct pm_notifier notifier = {
#if defined(CONFIG_JANUS_POWER_STATS) && defined(CONFIG_SF32LB52X_DEEP_SLEEP)
	.state_entry = pm_prepare,
#endif
	.state_exit = resumed,
};

#if defined(CONFIG_RTC_SF32LB) && defined(CONFIG_RTC_CALIBRATION)
/* Use the same measured LRC10 rate for the calendar and the wake timer.
 * The measurement also identifies the crystal, which needs no RC trim. */
static void calibrate_rtc(uint32_t rate_mhz)
{
	const struct device *rtc = DEVICE_DT_GET(DT_ALIAS(rtc));
	uint32_t frequency;
	int rc;

	if (rate_mhz < 7000000U || rate_mhz > 13000000U || !device_is_ready(rtc))
		return;
	frequency = DIV_ROUND_CLOSEST((int64_t)rate_mhz * 1000000U, CONFIG_RTC_SF32LB_LRC_HZ);
	rc = rtc_set_calibration(rtc, rtc_calibration_from_frequency(frequency));
	if (rc)
		LOG_WRN("RTC calibration failed (%d)", rc);
}
#endif

/* No more than the latency: retained sleep waits for the panel anyway, and the measured rate of the
 * low-speed clock stays as it is. So short a time would not be enough for another one. */
void port_power_prepare(bool on)
{
	static struct pm_policy_latency_request devices;
	static bool requested;

	if (on == requested)
		return;
	requested = on;
	if (on)
		pm_policy_latency_request_add(&devices, POWER_DISPLAY_LATENCY_US);
	else
		pm_policy_latency_request_remove(&devices);
}

void port_power_screen(bool on)
{
	static bool registered;
	uint32_t rate;

	board_idle_enable(false);
	if (on) {
		if (!visible) {
#ifdef CONFIG_JANUS_CPU_GOVERNOR
			port_cpu_screen(true);
#else
			pm_policy_latency_request_add(&display, POWER_DISPLAY_LATENCY_US);
#endif
			visible = true;
		}
		if (!registered) {
			pm_retention_init();
#ifdef CONFIG_JANUS_POWER_STATS
			monitor_clocks();
#endif
			pm_capture(ACTIVE);
			pm_notifier_register(&notifier);
			registered = true;
		}
		sf32lb_pm_measure_begin();
		return;
	}
	pm_capture(BLANK);
	if (visible) {
#ifdef CONFIG_JANUS_CPU_GOVERNOR
		port_cpu_screen(false);
#else
		pm_policy_latency_request_remove(&display);
#endif
		visible = false;
	}
	rate = sf32lb_pm_measure_end();
#if defined(CONFIG_RTC_SF32LB) && defined(CONFIG_RTC_CALIBRATION)
	calibrate_rtc(rate);
#endif
	if (!rate || !wake_keys_armed()) {
		LOG_WRN("AON not ready, staying on SysTick");
		return;
	}
	LOG_DBG("AON rate %u mHz", rate);
	board_idle_enable(true);
}

#else
const struct pm_state_info *pm_policy_next_state(uint8_t cpu, int32_t ticks)
{
	ARG_UNUSED(cpu);
	ARG_UNUSED(ticks);
	return NULL;
}
#endif
