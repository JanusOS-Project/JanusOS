/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief The simulator's step sensor: a fake behind Zephyr's sensor interface, on the channel of
 * janus/drivers/sensor/health.h (janus,sim-health in the devicetree), which the health service
 * reads as it reads a real one. Only the debug commands change it.
 */
#ifndef PORTS_SIM_SIM_HEALTH_H
#define PORTS_SIM_SIM_HEALTH_H

#include <stdint.h>

/**
 * @brief Change what the sensor has counted. The health service sees it at its next reading.
 *
 * @param steps The steps counted since it started.
 */
void sim_health_set(uint32_t steps);

#endif /* PORTS_SIM_SIM_HEALTH_H */
