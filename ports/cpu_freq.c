// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Combine the aggregate Zephyr latency constraint with display-time CPU load.
 */

#include "cpu_freq.h"
#include "power/latency.h"
#include "power/governor.h"
#ifdef CONFIG_JANUS_POWER_STATS
#include "trace/power.h"
#endif

#include <zephyr/kernel.h>
#include <zephyr/cpu_freq/cpu_freq.h>
#include <zephyr/pm/device.h>
#include <zephyr/pm/policy.h>
#include <zephyr/sys/cpu_load.h>

static struct pm_policy_latency_subscription subscription;
static bool urgent, faulted;
static unsigned current;

#ifdef CONFIG_JANUS_CPU_GOVERNOR
#define STATE_ENTRY(node) PSTATE_DT_GET(node),
static const struct pstate *const states[] = { DT_FOREACH_CHILD_STATUS_OKAY(
	DT_PATH(performance_states), STATE_ENTRY) };

BUILD_ASSERT(DT_NODE_CHILD_IDX(DT_ALIAS(cpu_active)) == 0);
BUILD_ASSERT(ARRAY_SIZE(states) >= 2);
BUILD_ASSERT(IS_ENABLED(CONFIG_CPU_LOAD_BACKEND_IDLE_HOOK));
#ifdef CONFIG_CPU_LOAD_LOG_PERIODICALLY
BUILD_ASSERT(CONFIG_CPU_LOAD_LOG_PERIODICALLY == 0);
#endif
BUILD_ASSERT(CONFIG_JANUS_CPU_DROP_PERCENT < CONFIG_JANUS_CPU_RAISE_PERCENT);

static const struct power_load_limits limits = {
	.high = CONFIG_JANUS_CPU_RAISE_PERCENT * 10,
	.low = CONFIG_JANUS_CPU_DROP_PERCENT * 10,
	.samples = CONFIG_JANUS_CPU_DROP_SAMPLES,
	.hold_ms = CONFIG_JANUS_CPU_BOOST_MS,
};
static bool sampling;
static struct power_governor governor;
#else
static const struct pstate *const states[] = {
	PSTATE_DT_GET(DT_ALIAS(cpu_active)),
	PSTATE_DT_GET(DT_ALIAS(cpu_idle)),
};
#endif

/* Interrupts are masked. The synchronous provider checks its own bus masters
 * again before changing any clock. A busy bus leaves the previous point intact. */
static void select_rate(unsigned next)
{
	int rc;

	if (next == current || (next && faulted))
		return;
	if (IS_ENABLED(CONFIG_PM_DEVICE) && pm_device_is_any_busy())
		return;
	rc = cpu_freq_pstate_set(states[next]);
	if (rc == -EBUSY)
		return;
	if (rc) {
		faulted = true;
		/* A failed transition can leave the actual source uncertain.
		 * Ask for the nominal state before returning to the requester. */
		current = cpu_freq_pstate_set(states[0]) ? ARRAY_SIZE(states) : 0;
	} else {
		current = next;
	}
#ifdef CONFIG_JANUS_CPU_GOVERNOR
	/* Never combine cycle counts from opposite sides of a rate change. */
	if (sampling)
		(void)cpu_load_get(true);
#endif
#ifdef CONFIG_JANUS_POWER_STATS
	pmon_rate(sys_clock_hw_cycles_per_sec(), rc == 0);
#endif
}

#ifdef CONFIG_JANUS_CPU_GOVERNOR
static void sample(struct k_timer *timer)
{
	unsigned int key = irq_lock();

	ARG_UNUSED(timer);
	if (sampling) {
		int load = cpu_load_get(true);
		unsigned next = power_next_rate(&governor, &limits, current, ARRAY_SIZE(states) - 1,
						k_uptime_get_32(), load, urgent || faulted);

#ifdef CONFIG_JANUS_POWER_STATS
		pmon_load(load, governor.boosted);
#endif
		select_rate(next);
	}
	irq_unlock(key);
}

static K_TIMER_DEFINE(meter, sample, NULL);

void port_cpu_screen(bool on)
{
	unsigned int key = irq_lock();
	k_timeout_t interval = K_MSEC(CONFIG_JANUS_CPU_SAMPLE_MS);

	if (on && !sampling) {
		power_boost(&governor, k_uptime_get_32());
		select_rate(0);
		(void)cpu_load_get(true);
		sampling = true;
		k_timer_start(&meter, interval, interval);
	} else if (!on && sampling) {
		sampling = false;
		k_timer_stop(&meter);
		governor = (struct power_governor){ 0 };
	}
	irq_unlock(key);
}

void port_cpu_interact(void)
{
	unsigned int key = irq_lock();

	if (sampling) {
		power_boost(&governor, k_uptime_get_32());
		select_rate(0);
	}
	irq_unlock(key);
}
#endif

/* Zephyr already holds the latency spinlock. Do not sleep, log, or
 * change latency constraints here. Relaxation only permits a later drop. */
static void latency_changed(int32_t us)
{
#ifdef CONFIG_JANUS_POWER_STATS
	pmon_latency(us);
#endif
	urgent = power_wants_fast(us);
	if (urgent)
		select_rate(0);
}

static int bind_frequency(void)
{
	pm_policy_latency_changed_subscribe(&subscription, latency_changed);
	return 0;
}

SYS_INIT(bind_frequency, PRE_KERNEL_1, 1);

void port_cpu_idle(void)
{
	unsigned int key = irq_lock();
	bool idle = !urgent;

#ifdef CONFIG_JANUS_CPU_GOVERNOR
	idle = idle && !sampling;
#endif
	select_rate(idle && !faulted ? ARRAY_SIZE(states) - 1 : 0);
	irq_unlock(key);
}
