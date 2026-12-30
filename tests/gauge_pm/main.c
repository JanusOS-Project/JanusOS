// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * A runtime-managed ADC beneath the real composite gauge and voltage divider.
 */

#include "power/power_hw.h"

#include <zephyr/drivers/adc.h>
#include <zephyr/pm/device.h>
#include <zephyr/pm/device_runtime.h>

#include <stdio.h>
#include <stdlib.h>

static int failures;
static int starts;
static int stops;
static int reads;
static int fail_after;
static bool powered;
static bool fail_start;

static int change(const struct device *dev, enum pm_device_action action)
{
	ARG_UNUSED(dev);
	switch (action) {
	case PM_DEVICE_ACTION_RESUME:
		if (fail_start)
			return -EIO;
		starts++;
		powered = true;
		return 0;
	case PM_DEVICE_ACTION_SUSPEND:
		stops++;
		powered = false;
		return 0;
	default:
		return -ENOTSUP;
	}
}

static int setup(const struct device *dev, const struct adc_channel_cfg *channel)
{
	ARG_UNUSED(dev);
	return channel->channel_id == 0 ? 0 : -EINVAL;
}

static int sample(const struct device *dev, const struct adc_sequence *seq)
{
	ARG_UNUSED(dev);
	if (!powered || seq->buffer_size < sizeof(uint16_t))
		return -EIO;
	if (++reads == fail_after)
		return -EIO;
	*(uint16_t *)seq->buffer = 3900;
	return 0;
}

static DEVICE_API(adc, api) = {
	.channel_setup = setup,
	.read = sample,
	.ref_internal = 32768,
};

#define ADC DT_NODELABEL(gpadc)
PM_DEVICE_DT_DEFINE(ADC, change);
DEVICE_DT_DEFINE(ADC, NULL, PM_DEVICE_DT_GET(ADC), NULL, NULL, POST_KERNEL,
		 CONFIG_ADC_INIT_PRIORITY, &api);

static void check(bool pass, const char *name)
{
	if (!pass) {
		printf("failed %s\n", name);
		failures++;
	}
}

static void idle(void)
{
	check(!powered && starts == stops, "balanced ADC supply");
	check(pm_device_runtime_usage(DEVICE_DT_GET(ADC)) == 0, "ADC released");
	check(pm_device_runtime_usage(DEVICE_DT_GET(DT_NODELABEL(vbat))) == 0, "divider released");
	check(pm_device_runtime_usage(DEVICE_DT_GET(DT_ALIAS(fuel_gauge0))) == 0, "gauge released");
}

static void changed(void)
{
}

int main(void)
{
	struct power_sample value;
	int count;

	check(power_hw_init(changed) == 0, "gauge ready");
	starts = stops = reads = 0;
	idle();
	check(power_hw_read(&value) == 0 && value.millivolts == 3900, "calibrated reading");
	check(starts == 1 && reads == CONFIG_JANUS_POWER_SAMPLES, "one start per batch");
	idle();

	fail_after = reads + 7;
	check(power_hw_read(&value) != 0 && reads == fail_after, "mid-batch error");
	idle();
	count = reads;
	fail_start = true;
	check(power_hw_read(&value) != 0 && reads == count, "supply not ready");
	idle();
	fail_start = false;
	check(power_hw_read(&value) == 0 && starts == 3, "retry");
	idle();
	printf("%d failure(s)\n", failures);
	exit(failures != 0);
}
