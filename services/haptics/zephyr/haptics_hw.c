// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The haptics service's backend, see haptics_hw.h: the devicetree's "vibrator", a gpio-erm
 * motor (drivers/haptics/haptics_gpio_erm.c), the same on the watches and on QEMU, where its
 * pin is on the emulated GPIO controller. A board without it, or a build without the driver,
 * has no motor, and the service answers DC_ENOENT.
 */
#include "haptics/haptics_hw.h"

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/haptics.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/util.h>

#include <errno.h>

LOG_MODULE_REGISTER(svc_haptics, CONFIG_JANUS_SVC_HAPTICS_LOG_LEVEL);

#define VIBRATOR DT_NODELABEL(vibrator)

#if DT_NODE_HAS_STATUS_OKAY(VIBRATOR) && DT_NODE_HAS_COMPAT(VIBRATOR, gpio_erm) && \
	defined(CONFIG_HAPTICS_GPIO_ERM)

/* The driver's limit must never end a pulse the service still times */
BUILD_ASSERT(CONFIG_JANUS_HAPTICS_DETENT_MS < DT_PROP(VIBRATOR, max_on_ms),
	     "the detent pulse must be shorter than the vibrator's max-on-ms");
BUILD_ASSERT(CONFIG_JANUS_HAPTICS_EDGE_MS < DT_PROP(VIBRATOR, max_on_ms),
	     "the edge pulse must be shorter than the vibrator's max-on-ms");
BUILD_ASSERT(CONFIG_JANUS_HAPTICS_ALERT_MS < DT_PROP(VIBRATOR, max_on_ms),
	     "the alert pulse must be shorter than the vibrator's max-on-ms");

static const struct device *const s_motor = DEVICE_DT_GET(VIBRATOR);

/* On an emulated GPIO, the simulator's: each pulse is logged, there and nowhere else */
#define SIMULATED DT_NODE_HAS_COMPAT(DT_GPIO_CTLR(VIBRATOR, gpios), zephyr_gpio_emul)

bool haptics_hw_ready(void)
{
	return device_is_ready(s_motor);
}

int haptics_hw_start(void)
{
	return haptics_start_output(s_motor);
}

int haptics_hw_stop(void)
{
	return haptics_stop_output(s_motor);
}

#else

#define SIMULATED 0

bool haptics_hw_ready(void)
{
	return false;
}

int haptics_hw_start(void)
{
	return -ENODEV;
}

int haptics_hw_stop(void)
{
	return -ENODEV;
}

#endif

void haptics_hw_started(const char *pattern)
{
#if SIMULATED
	LOG_INF("play %s", pattern);
#else
	ARG_UNUSED(pattern);
#endif
}
