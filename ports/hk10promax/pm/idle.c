// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Select native Zephyr power states without creating periodic deadlines.
 */

#include "idle.h"
#include "edges.h"
#include "audit.h"
#include "retention.h"
#include "../../power.h"
#include "../../cpu_freq.h"
#include "power/idle.h"
#include "power/forecast.h"
#include "osal/thread.h"
#include "trace/idle.h"
#include "trace/power.h"
#include "trace/usage.h"

#include <zephyr/kernel.h>
#include <zephyr/pm/device.h>
#include <zephyr/pm/policy.h>
#include <soc.h>

static const struct pm_state_info timer_idle = PM_STATE_INFO_DT_INIT(DT_NODELABEL(timer_idle));
static atomic_t enabled;
static struct idle_retry retry;

#if defined(CONFIG_SF32LB52X_DEEP_SLEEP) && defined(CONFIG_JANUS_SCREEN_POWER_DOWN)
#define RETAINED_IDLE
static const struct pm_state_info retained = PM_STATE_INFO_DT_INIT(DT_NODELABEL(retained_idle));
static struct idle_recheck recheck;
/* The last bounded wait or refused handoff was for the low core */
static bool radio_refused;
#endif

#ifdef CONFIG_JANUS_IDLE_POLICY
static struct idle_cost cost;
static struct power_cadence pin, radio;
static uint32_t pins, start_ms;

static void observe_irq(const struct sf32lb_wake *w)
{
	/* Default Zephyr notifier order precedes SysTick compensation.
	 * Anchor observations to the admission time plus the measured wait.
	 * The next decision uses the compensated kernel clock. */
	uint32_t now = start_ms + (w->idle_us + w->transition_us) / 1000U;

	if (!w->entered || w->expired)
		return;
	if (w->lp_wake)
		power_observe_irq(&radio, now);
	if (!w->pins)
		return;
	if (w->pins != pins) {
		pin = (struct power_cadence){ 0 };
		pins = w->pins;
	}
	if (is_power_of_two(pins))
		power_observe_irq(&pin, now);
}
#endif

void board_idle_enable(bool available)
{
	unsigned int key = irq_lock();

	atomic_set(&enabled, available);
	if (available) {
		retry.waiting = false;
#ifdef RETAINED_IDLE
		recheck = (struct idle_recheck){ 0 };
#endif
#ifdef CONFIG_JANUS_IDLE_POLICY
		/* A new interactive session may have changed the producers. */
		pin = (struct power_cadence){ 0 };
		radio = (struct power_cadence){ 0 };
		cost.penalty = 0;
#endif
	}
	irq_unlock(key);
}

void board_idle_observe(enum pm_state state, const struct sf32lb_wake *w)
{
	ARG_UNUSED(state);
	if (!w->armed) {
		if (!sf32lb_pm_clock_ready())
			atomic_clear(&enabled);
		else
			retry = (struct idle_retry){ k_uptime_get_32(), true };
	}
#ifdef RETAINED_IDLE
	if (w->deep)
		recheck = (struct idle_recheck){ 0 };
	else if (w->limited && w->expired)
		recheck.expired = true;
	if (w->armed && !w->entered && w->declined && w->declined != SF32LB_PM_INTERRUPTED) {
		recheck.declined = true;
		radio_refused = w->declined == SF32LB_PM_LCPU;
	}
#endif
#ifdef CONFIG_JANUS_IDLE_POLICY
	observe_irq(w);
	if (state == PM_STATE_SUSPEND_TO_IDLE) {
		idle_observe(&cost, w->transition_us, w->deep ? w->idle_us : 0);
#ifdef CONFIG_JANUS_POWER_STATS
		if (w->deep)
			pmon_transition(w->transition_us, cost.overhead_us);
#endif
	}
#endif
#ifdef CONFIG_JANUS_POWER_STATS
	pmon_outcome(w->deep, w->transition_us, w->idle_us);
#endif
}

bool board_idle_awaits_radio(void)
{
#ifdef RETAINED_IDLE
	return radio_refused;
#else
	return false;
#endif
}

/* CPUFreq and retained waits share the device checks, but neither
 * feature depends on the other being built or granted by policy. */
#if defined(CONFIG_JANUS_SCREEN_POWER_DOWN) && \
	(defined(CONFIG_JANUS_CPU_FREQ) || defined(RETAINED_IDLE))
#define CHECK_IDLE_DEVICES
static bool stopped(const struct device *dev)
{
	enum pm_device_state state;

	return !pm_device_state_get(dev, &state) && state == PM_DEVICE_STATE_SUSPENDED;
}

static bool panel_stopped(void)
{
	return stopped(DEVICE_DT_GET(DT_CHOSEN(zephyr_display))) &&
	       stopped(DEVICE_DT_GET(DT_BUS(DT_CHOSEN(zephyr_display))));
}
#endif

const struct pm_state_info *pm_policy_next_state(uint8_t cpu, int32_t ticks)
{
	const struct pm_state_info *selected = NULL;
	enum pmon_reason reason = PMON_CONSTRAINT;
	uint32_t deadline, budget, minimum = 0, limit = 0;
	uint8_t penalty = 0;
#ifdef CHECK_IDLE_DEVICES
	bool ready;
#endif
#ifdef CONFIG_JANUS_USAGE
	const char *thread;
	uint64_t left = 0;
#endif

	ARG_UNUSED(cpu);
	if (wake_keys_pending() || !port_dark_idle())
		return NULL;
	/* Zephyr already took the minimum of timeouts and policy events.
	 * A forecast only changes this comparison, never the alarm. */
	deadline = ticks == K_TICKS_FOREVER ? UINT32_MAX :
					      MIN(k_ticks_to_us_floor64(ticks), UINT32_MAX);
	budget = deadline;
#ifdef CONFIG_JANUS_USAGE
	/* The earliest wait of a thread is the deadline, or something else is before it */
	thread = osal_thread_waiting(&left);
	usage_deadline(thread != NULL && left <= deadline ? thread : NULL, left);
#endif
#ifdef RETAINED_IDLE
	minimum = retained.min_residency_us;
#ifdef CONFIG_JANUS_IDLE_POLICY
	start_ms = k_uptime_get_32();
	budget = power_irq_budget(&radio, start_ms, budget);
	budget = MIN(budget, power_irq_budget(&pin, start_ms, deadline));
	minimum = idle_min_us(&cost, minimum, CONFIG_JANUS_IDLE_COST_RATIO);
	penalty = cost.penalty;
#endif
#endif
	if (!pm_policy_state_is_available(timer_idle.state, timer_idle.substate_id))
		goto done;
#ifdef CHECK_IDLE_DEVICES
	ready = panel_stopped() && !pm_device_is_any_busy();
#ifdef CONFIG_JANUS_CPU_FREQ
	if (ready && (!IS_ENABLED(CONFIG_JANUS_IDLE_POLICY) ||
		      idle_fits(budget, timer_idle.min_residency_us, timer_idle.exit_latency_us)))
		port_cpu_idle();
#endif
#endif
	if (!atomic_get(&enabled) || !sf32lb_pm_clock_ready() ||
	    (retry.waiting && !idle_can_arm(&retry, k_uptime_get_32()))) {
		reason = PMON_UNCALIBRATED;
		goto done;
	}
	if (!idle_fits(deadline, timer_idle.min_residency_us, timer_idle.exit_latency_us)) {
		reason = PMON_WINDOW;
		goto done;
	}
	selected = &timer_idle;
#ifdef RETAINED_IDLE
	if (!idle_fits(deadline, retained.min_residency_us, retained.exit_latency_us)) {
		reason = PMON_FLOOR;
	} else if (!ready || !pm_retention_ok() ||
		   !pm_policy_state_is_available(retained.state, retained.substate_id)) {
		reason = PMON_CONSTRAINT;
	} else if (!idle_fits(deadline, minimum, retained.exit_latency_us)) {
		reason = PMON_TRANSITION_COST;
	} else if (!idle_fits(budget, minimum, retained.exit_latency_us)) {
		reason = PMON_PREDICTED;
	} else if (recheck.declined || sf32lb_pm_lcpu_busy()) {
		/* Only the low core or a refused handoff is in the way, for some milliseconds as
		 * a rule, and the deadline can be a minute away. */
		radio_refused = sf32lb_pm_lcpu_busy() || (recheck.declined && radio_refused);
		reason = radio_refused ? PMON_RADIO_ACTIVE : PMON_CONSTRAINT;
		limit = idle_recheck_us(&recheck);
	} else {
		pm_capture(ENTRY);
		reason = PMON_RETAIN;
		selected = &retained;
	}
#else
	reason = PMON_NO_RETENTION;
#endif
done:
	sf32lb_pm_limit_wait(limit);
#ifdef CONFIG_JANUS_POWER_STATS
	if (reason == PMON_WINDOW)
		pmon_blocked(PMON_DEADLINE);
	if (reason == PMON_CONSTRAINT || reason == PMON_RADIO_ACTIVE)
		pmon_blocked(PMON_BUSY);
	pmon_choice(reason, deadline, budget, minimum, penalty);
#else
	ARG_UNUSED(reason);
	ARG_UNUSED(budget);
	ARG_UNUSED(minimum);
	ARG_UNUSED(penalty);
#endif
	return selected;
}
