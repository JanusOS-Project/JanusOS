/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief Sensor channels of heart rate and step sensors.
 *
 * Zephyr's sensor interface has no channels for a heart rate or a step count, so the drivers
 * of such sensors answer these private ones: the simulator's fake sensor (janus,sim-health)
 * and, later, the watch's heart rate chip. The health service reads them through
 * sensor_sample_fetch() and sensor_channel_get(), the value in val1 and val2 = 0.
 */
#ifndef DRIVERS_SENSOR_HEALTH_H
#define DRIVERS_SENSOR_HEALTH_H

#include <zephyr/drivers/sensor.h>

/** Private sensor channels of heart rate and step sensors. */
enum janus_sensor_channel {
	/** Heart rate, in beats per minute; 0 when there is none, as off the wrist. */
	JANUS_SENSOR_CHAN_HR_BPM = SENSOR_CHAN_PRIV_START,
	/** How sure the sensor is of the heart rate, 0 to 100. */
	JANUS_SENSOR_CHAN_HR_CONFIDENCE,
	/** Steps counted since the sensor started. */
	JANUS_SENSOR_CHAN_STEPS,
};

#endif /* DRIVERS_SENSOR_HEALTH_H */
