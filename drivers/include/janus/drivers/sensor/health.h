/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief Sensor channel of step sensors.
 *
 * Zephyr's sensor interface has no channel for a step count, so the simulator's fake sensor
 * (janus,sim-health) answers a private one. The health service reads it through
 * sensor_sample_fetch() and sensor_channel_get(), the value in val1 and val2 = 0.
 */
#ifndef DRIVERS_SENSOR_HEALTH_H
#define DRIVERS_SENSOR_HEALTH_H

#include <zephyr/drivers/sensor.h>

/** Private sensor channels of step sensors. */
enum janus_sensor_channel {
	/** Steps counted since the sensor started. */
	JANUS_SENSOR_CHAN_STEPS = SENSOR_CHAN_PRIV_START,
};

#endif /* DRIVERS_SENSOR_HEALTH_H */
