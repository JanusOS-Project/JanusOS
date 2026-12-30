/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Threshold hysteresis shared by battery events and retained state.
 */

/**
 * @file
 * @brief Classify battery warnings with separate falling and recovery edges.
 */
#ifndef JANUS_POWER_LEVEL_H
#define JANUS_POWER_LEVEL_H

#include <stdbool.h>
#include <stdint.h>

/**
 * @brief Decide whether one warning threshold is still active.
 * @param active True if the previous valid sample was in this band.
 * @param percent Current estimate in percent.
 * @param threshold Exclusive threshold. Zero disables this warning.
 * @param hysteresis Additional percentage points needed for recovery.
 * @return True below the threshold or within the recovery band.
 */
static inline bool power_below(bool active, uint8_t percent, uint8_t threshold, uint8_t hysteresis)
{
	unsigned recovery = threshold + (active ? hysteresis : 0U);

	return threshold && percent < (recovery > 100 ? 100 : recovery);
}

#endif
