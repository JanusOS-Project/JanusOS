// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The BD1688 in a program that does not measure, as JBM: both of its lights off once, as the device
 * starts, and nothing after that. A program that ended in the middle of a measurement leaves the
 * chip lit, as a restart resets the processor alone.
 *
 * Only a chip that says it converts is written to, and nothing is said of one that is not there.
 */
#define DT_DRV_COMPAT hk_bd1688

#include "bd1688_chip.h"

#include <zephyr/logging/log.h>

LOG_MODULE_REGISTER(bd1688, CONFIG_SENSOR_LOG_LEVEL);

static int init(const struct device *dev)
{
	const struct bd1688_wires *w = dev->config;
	uint8_t control;
	int rc;

	if (!i2c_is_ready_dt(&w->bus) || !gpio_is_ready_dt(&w->lamp))
		return -ENODEV;
	rc = gpio_pin_configure_dt(&w->lamp, GPIO_OUTPUT_INACTIVE);
	if (!rc)
		rc = bd1688_reach(w);
	if (rc)
		return rc;
	rc = i2c_reg_read_byte_dt(&w->bus, BD1688_CONTROL, &control);
	if (!rc && (control == BD1688_CONVERT || control == BD1688_HELD)) {
		rc = bd1688_put_out(w);
		if (rc)
			LOG_WRN("does not go dark (%d)", rc);
		else
			LOG_INF("was left lit: dark");
	}
	bd1688_release(w);
	return 0;
}

#define DARK_DEFINE(i)                                                      \
	static const struct bd1688_wires wires_##i = BD1688_WIRES_INST(i);  \
	DEVICE_DT_INST_DEFINE(i, init, NULL, NULL, &wires_##i, POST_KERNEL, \
			      CONFIG_SENSOR_INIT_PRIORITY, NULL);

DT_INST_FOREACH_STATUS_OKAY(DARK_DEFINE)
