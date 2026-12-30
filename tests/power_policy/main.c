// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Exercise concurrent workload ownership without board hardware.
 */

#include "power/latency.h"
#include "harness.h"
#include "../../ports/cpu_freq.h"

#include <zephyr/kernel.h>
#include <zephyr/pm/policy.h>
#include <zephyr/cpu_freq/cpu_freq.h>

#include <stdio.h>
#include <stdlib.h>

static int failures;
static volatile unsigned rate = 9;
static unsigned changes;
static bool reject, busy;

#define DEFINE_RATE(node)                                                         \
	static const unsigned _CONCAT(test_id_, node) = DT_PROP(node, pstate_id); \
	PSTATE_DT_DEFINE(node, &_CONCAT(test_id_, node))

DT_FOREACH_CHILD_STATUS_OKAY(DT_PATH(performance_states), DEFINE_RATE)

int cpu_freq_pstate_set(const struct pstate *state)
{
	unsigned target = *(const unsigned *)state->config;

	changes++;
	if (busy)
		return -EBUSY;
	if (reject && target == 17)
		return -EAGAIN;
	rate = target;
	return 0;
}

void power_check(bool ok, const char *file, int line)
{
	if (!ok) {
		printf("power policy failed at %s:%d\n", file, line);
		failures++;
	}
}

#ifdef CONFIG_JANUS_CPU_GOVERNOR
static volatile int demand;
static volatile unsigned samples;

int __wrap_cpu_load_get(bool reset);

int __wrap_cpu_load_get(bool reset)
{
	if (reset)
		samples++;
	return demand;
}

static void test_meter(void)
{
	struct pm_policy_latency_request transfer;
	unsigned stopped;

	port_cpu_screen(true);
	CHECK(rate == 9);
	k_msleep(80);
	CHECK(rate == 9);
	k_msleep(100);
	CHECK(rate == 25);
	k_msleep(100);
	CHECK(rate == 42);
	k_msleep(100);
	CHECK(rate == 17);
	demand = 810;
	k_msleep(50);
	CHECK(rate == 42);
	demand = 450;
	k_msleep(100);
	CHECK(rate == 42);
	busy = true;
	port_cpu_interact();
	CHECK(rate == 42);
	busy = false;
	k_msleep(50);
	CHECK(rate == 9);
	demand = 0;
	pm_policy_latency_request_add(&transfer, POWER_STORAGE_LATENCY_US);
	k_msleep(400);
	CHECK(rate == 9);
	pm_policy_latency_request_remove(&transfer);
	k_msleep(400);
	CHECK(rate == 17);
	port_cpu_interact();
	CHECK(rate == 9);
	port_cpu_screen(false);
	port_cpu_idle();
	stopped = samples;
	port_cpu_interact();
	k_msleep(200);
	CHECK(rate == 17 && samples == stopped);
	port_cpu_screen(true);
	CHECK(rate == 9);
	port_cpu_screen(false);
	changes = 0;
}
#endif

static void test_demand(void)
{
	struct pm_policy_latency_request ui, transfer, io, gauge;
	unsigned before;

	CHECK(!power_wants_fast(SYS_FOREVER_US));
	CHECK(!power_wants_fast(POWER_SENSOR_LATENCY_US));
	CHECK(power_wants_fast(POWER_RADIO_LATENCY_US));

	port_cpu_idle();
	CHECK(rate == 17 && changes == 1);
	pm_policy_latency_request_add(&ui, POWER_DISPLAY_LATENCY_US);
	CHECK(rate == 9 && changes == 2);
	pm_policy_latency_request_add(&transfer, POWER_TRANSFER_LATENCY_US);
	pm_policy_latency_request_remove(&ui);
	port_cpu_idle();
	CHECK(rate == 9 && changes == 2);
	pm_policy_latency_request_add(&io, POWER_STORAGE_LATENCY_US);
	pm_policy_latency_request_remove(&transfer);
	port_cpu_idle();
	CHECK(rate == 9);
	pm_policy_latency_request_update(&io, POWER_SENSOR_LATENCY_US);
	CHECK(rate == 9);
	port_cpu_idle();
	CHECK(rate == 17);
	pm_policy_latency_request_add(&gauge, POWER_GAUGE_LATENCY_US);
	port_cpu_idle();
	CHECK(rate == 9);
	pm_policy_latency_request_remove(&gauge);
	port_cpu_idle();
	CHECK(rate == 17);
	pm_policy_latency_request_update(&io, POWER_RADIO_LATENCY_US);
	CHECK(rate == 9);
	pm_policy_latency_request_remove(&io);
	CHECK(rate == 9);

	/* Refusal restores nominal and prevents a failing idle loop. */
	before = changes;
	reject = true;
	port_cpu_idle();
	CHECK(rate == 9 && changes == before + 2);
	port_cpu_idle();
	CHECK(changes == before + 2);
}

int main(void)
{
	test_power_rules();
#ifdef CONFIG_JANUS_CPU_GOVERNOR
	test_meter();
#endif
	test_demand();
	printf("%d failure(s)\n", failures);
	exit(failures != 0);
}
