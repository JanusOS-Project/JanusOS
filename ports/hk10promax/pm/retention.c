// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Inhibit further retained waits after a failed handoff or PSRAM probe.
 */

#include "retention.h"
#include "trace/power.h"
#include <zephyr/cache.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <soc.h>

LOG_MODULE_DECLARE(port, CONFIG_JANUS_PORT_LOG_LEVEL);

static bool inhibited;

void pm_retention_init(void)
{
#ifdef CONFIG_SF32LB52X_PM_STAMP
	unsigned stage = sf32lb_pm_previous_stage();

	inhibited = stage != 0;
	LOG_INF("PM prior SRAM stage %u (0 means complete or unavailable)", stage);
#endif
}

bool pm_retention_ok(void)
{
	return !inhibited;
}

#ifdef CONFIG_JANUS_POWER_STATS
/* Exercise three different parts of the mapped data window. Only these
 * whole cache lines belong to the probe. Never inspect a live client's
 * allocations, even when the display and motion sensor appear idle. */
static uint32_t probe_data[32] __aligned(CONFIG_DCACHE_LINE_SIZE) = { 1 };
static uint32_t probe_zero[64] __aligned(CONFIG_DCACHE_LINE_SIZE);
static uint32_t probe_noinit[32] __noinit __aligned(CONFIG_DCACHE_LINE_SIZE);

BUILD_ASSERT(sizeof(probe_data) % CONFIG_DCACHE_LINE_SIZE == 0);
BUILD_ASSERT(sizeof(probe_zero) % CONFIG_DCACHE_LINE_SIZE == 0);
BUILD_ASSERT(sizeof(probe_noinit) % CONFIG_DCACHE_LINE_SIZE == 0);

static const struct {
	uint32_t *start;
	size_t count;
} samples[] = {
	{ probe_data, ARRAY_SIZE(probe_data) },
	{ probe_zero, ARRAY_SIZE(probe_zero) },
	{ probe_noinit, ARRAY_SIZE(probe_noinit) },
};
static uint32_t seed;
static bool prepared;

static bool check_regions(bool fill)
{
	unsigned index = 0;

	for (size_t i = 0; i < ARRAY_SIZE(samples); i++) {
		uint32_t *base = samples[i].start;
		size_t bytes = samples[i].count * sizeof(*base);

		if (!fill && sys_cache_data_invd_range(base, bytes))
			return false;
		for (size_t j = 0; j < samples[i].count; j++, index++) {
			uint32_t expected = seed ^ (index * 0x01010101U);

			if (fill)
				base[j] = expected;
			else if (base[j] != expected)
				return false;
		}
		if (fill && sys_cache_data_flush_and_invd_range(base, bytes))
			return false;
	}
	return true;
}

void pm_prepare(enum pm_state state)
{
	if (state != PM_STATE_SUSPEND_TO_IDLE)
		return;
	seed += 0x9e3779b9U;
	prepared = check_regions(true);
}

void pm_verify(const struct sf32lb_wake *wake)
{
	enum pmon_supply supply = PMON_SUPPLY_OTHER;

	if (wake->deep)
		inhibited |= !prepared || !check_regions(false);
	if (wake->d0)
		supply = PMON_SUPPLY_D0;
	else if (wake->d1)
		supply = PMON_SUPPLY_D1;
	pmon_retention(wake->deep, !inhibited, supply);
}
#endif
