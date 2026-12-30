// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Inject a failed long timeout and count real supervisor deadlines on QEMU.
 */

#include "device.h"
#include "osal/osal.h"

#include <zephyr/device.h>
#include <zephyr/drivers/watchdog.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>

#define SHORT_MS CONFIG_JANUS_WDT_TIMEOUT_MS
#define LONG_MS	 CONFIG_JANUS_WDT_IDLE_TIMEOUT_MS
#define LOOK_MS	 CONFIG_JANUS_WDT_CHECK_MS

static bool started;
static bool reject;
static uint32_t limit;
static uint32_t feeds;
static uint32_t extended;

static int setup(const struct device *dev, uint8_t options)
{
	ARG_UNUSED(dev);
	if (options)
		return -ENOTSUP;
	if (!limit || started)
		return -EINVAL;
	started = true;
	return 0;
}

static int disable(const struct device *dev)
{
	ARG_UNUSED(dev);
	if (!started)
		return -EFAULT;
	started = false;
	limit = 0;
	return 0;
}

static int install(const struct device *dev, const struct wdt_timeout_cfg *cfg)
{
	ARG_UNUSED(dev);
	if (started || cfg->flags != WDT_FLAG_RESET_SOC)
		return -EBUSY;
	if (cfg->window.max == LONG_MS) {
		extended++;
		if (reject)
			return -EINVAL;
	}
	limit = cfg->window.max;
	return 3;
}

static int feed(const struct device *dev, int channel)
{
	ARG_UNUSED(dev);
	if (!started || channel != 3)
		return -EINVAL;
	feeds++;
	return 0;
}

static DEVICE_API(wdt, api) = {
	.setup = setup,
	.disable = disable,
	.install_timeout = install,
	.feed = feed,
};

DEVICE_DT_DEFINE(DT_ALIAS(watchdog0), NULL, NULL, NULL, NULL, POST_KERNEL, 89, &api);

static void require(bool pass, const char *operation)
{
	if (!pass) {
		printf("bad %s, limit %u\n", operation, limit);
		exit(1);
	}
}

/* A short errand in a quiet time gets the short timeout and gives it back without another look.
 * Work that goes on for longer waits for a quiet LOOK_MS again. */
static void errand(void)
{
	struct osal_wdog_stats before, after;
	uint32_t start;

	osal_wdog_stats(&before);
	osal_wdog_feed();
	require(limit == SHORT_MS, "errand");
	osal_wdog_idle();
	require(limit == LONG_MS, "return from an errand");
	osal_sleep_ms(LOOK_MS / 4);
	osal_wdog_feed();
	require(limit == SHORT_MS, "second part of an errand");
	osal_wdog_idle();
	require(limit == LONG_MS, "return from its second part");
	osal_sleep_ms(LONG_MS / 4);
	osal_wdog_stats(&after);
	require(after.checks == before.checks + 4, "looks for an errand");

	start = osal_time_ms();
	while (osal_time_ms() - start < LOOK_MS + LOOK_MS / 4) {
		osal_wdog_feed();
		require(limit == SHORT_MS, "steady work");
		osal_sleep_ms(LOOK_MS / 8);
	}
	osal_wdog_idle();
	require(limit == SHORT_MS, "end of steady work");
	osal_sleep_ms(LOOK_MS - 20);
	require(limit == SHORT_MS, "not quiet for long enough");
	osal_sleep_ms(40);
	require(limit == LONG_MS, "quiet at the first look");
}

void test_idle_device(void)
{
	struct osal_wdog_stats entry, next;

	require(started && limit == SHORT_MS && feeds > 0, "active");
	osal_wdog_idle();
	osal_sleep_ms(620);
	osal_wdog_stats(&entry);
	require(started && limit == LONG_MS && entry.idle_entries == 1, "idle");
	osal_sleep_ms(LONG_MS / 2);
	osal_wdog_stats(&next);
	require(next.checks == entry.checks + 1 && next.longest_ms >= LONG_MS / 2,
		"single idle feed");

	osal_wdog_feed();
	osal_wdog_stats(&next);
	require(started && limit == SHORT_MS && next.restores == 1, "resume before client");

	osal_wdog_idle();
	osal_sleep_ms(620);
	require(started && limit == LONG_MS, "second idle");
	errand();
	osal_wdog_wait(400);
	require(started && limit == SHORT_MS, "explicit wait");

	extended = 0;
	reject = true;
	osal_wdog_idle();
	osal_sleep_ms(1200);
	osal_wdog_stats(&next);
	require(extended == 1 && next.errors == 1 && limit == SHORT_MS && started,
		"one rejected reinstall, short timeout retained");
	osal_wdog_feed();
}
