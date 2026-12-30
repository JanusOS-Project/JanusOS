/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief The simulator's heart rate and step sensor: a fake behind Zephyr's sensor interface, on
 * the channels of janus/drivers/sensor/health.h (janus,sim-health in the devicetree), which the
 * health service reads as it reads a real one. Only the debug commands change it.
 */
#ifndef PORTS_SIM_SIM_HEALTH_H
#define PORTS_SIM_SIM_HEALTH_H

#include <stdbool.h>
#include <stdint.h>

/**
 * @brief Change what the sensor reads: the heart rate, and the steps if set_steps. The health
 * service sees them at its next reading.
 *
 * @param bpm       The heart rate, in beats a minute.
 * @param steps     The steps.
 * @param set_steps Whether steps is to be set.
 */
void sim_health_set(uint16_t bpm, uint32_t steps, bool set_steps);

#endif /* PORTS_SIM_SIM_HEALTH_H */
