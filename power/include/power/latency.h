/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Latency budgets for interactive work, transfers and sensor batches.
 */

/**
 * @file
 * @brief Maximum added wake latency for each kind of work, in microseconds.
 */
#ifndef JANUS_POWER_LATENCY_H
#define JANUS_POWER_LATENCY_H

#include <stdint.h>
#include <stdbool.h>

/** Budgets for the duration of an operation, excluding idle time between operations. */
enum power_latency {
	POWER_DISPLAY_LATENCY_US = 500,
	POWER_TRANSFER_LATENCY_US = 500,
	POWER_STORAGE_LATENCY_US = 500,
	POWER_RADIO_LATENCY_US = 2000,
	POWER_GAUGE_LATENCY_US = 2000,
	POWER_SENSOR_LATENCY_US = 4000
};

/**
 * @brief Translate aggregate latency into a workload performance requirement.
 * @param latency_us Strictest requested latency, negative when unconstrained.
 * @return True for interactive, radio and gauge deadlines.
 */
static inline bool power_wants_fast(int32_t latency_us)
{
	return latency_us >= 0 && latency_us <= POWER_RADIO_LATENCY_US;
}

#endif
