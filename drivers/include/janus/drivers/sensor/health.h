/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief Sensor channels of step and heart rate sensors.
 *
 * Zephyr's sensor interface has no channel for a step count, so the simulator's fake sensor
 * (janus,sim-health) answers a private one. The health service reads it through
 * sensor_sample_fetch() and sensor_channel_get(), the value in val1 and val2 = 0.
 *
 * A sensor that gives the light a pulse is found in (hk,bd1688) has Zephyr's own channels:
 * SENSOR_CHAN_GREEN for the readings of a second, one with each call, SENSOR_CHAN_AMBIENT_LIGHT for
 * the one without light and SENSOR_CHAN_PROX for whether it is on skin. What those do not tell is
 * here. All are counts, not lux.
 */
#ifndef DRIVERS_SENSOR_HEALTH_H
#define DRIVERS_SENSOR_HEALTH_H

#include <zephyr/drivers/sensor.h>

/** In place of a reading there is not, of SENSOR_CHAN_GREEN, SENSOR_CHAN_AMBIENT_LIGHT and
 * JANUS_SENSOR_CHAN_SECOND_LAMP. */
#define JANUS_SENSOR_NO_READING 0xffff

/** Private sensor channels of step and heart rate sensors. */
enum janus_sensor_channel {
	/** Steps counted since the sensor started. */
	JANUS_SENSOR_CHAN_STEPS = SENSOR_CHAN_PRIV_START,
	/** The counts of the reading with the second lamp alone lit, the one that tells skin. */
	JANUS_SENSOR_CHAN_SECOND_LAMP,
	/** The uptime the light of the second's first reading was counted at, val1 in s and val2 in
	 * us. The others follow it by 40 ms each. */
	JANUS_SENSOR_CHAN_UPTIME,
};

#endif /* DRIVERS_SENSOR_HEALTH_H */
