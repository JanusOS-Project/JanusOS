/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The health service's backend, in zephyr/sensor.c: the heart rate and step sensor. Called on
 * the system work queue only.
 */
#ifndef SERVICES_HEALTH_HEALTH_HW_H
#define SERVICES_HEALTH_HEALTH_HW_H

#include <stdint.h>

/* One reading of the sensor */
struct health_sample {
	/* Beats per minute; 0 when the sensor has none */
	uint16_t bpm;
	/* 0 to 100 */
	uint8_t confidence;
	/* Steps counted since the sensor started */
	uint32_t steps;
};

/*
 * Find the sensor, alias health-sensor0 in the devicetree.
 *
 * Returns 0, or -1 if the board has none or it is not ready.
 */
int health_hw_init(void);

/*
 * Read the sensor: fetch a sample, then its heart rate, confidence and steps.
 *
 * Returns 0, or -1 if there is no sensor or it could not be read.
 */
int health_hw_read(struct health_sample *s);

#endif /* SERVICES_HEALTH_HEALTH_HW_H */
