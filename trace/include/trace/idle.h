/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Optional policy observations at existing idle boundaries.
 */

/**
 * @file
 * @brief Count policy decisions separately from actual processor waits.
 */
#ifndef JANUS_TRACE_IDLE_H
#define JANUS_TRACE_IDLE_H

#include <stdbool.h>
#include <stdint.h>

/** Decisive condition when Zephyr consults the idle policy. */
enum pmon_reason {
	PMON_UNCALIBRATED, /**< Missing timer, invalid clock or pending retry. */
	PMON_WINDOW, /**< Actual deadline is too close for timer idle. */
	PMON_NO_RETENTION, /**< Timer idle only on this build. */
	PMON_FLOOR, /**< Insufficient time for the static residency and exit cost. */
	PMON_CONSTRAINT, /**< Another device or operation blocks this depth. */
	PMON_RADIO_ACTIVE, /**< A low core handshake is in progress. */
	PMON_TRANSITION_COST, /**< Recent handoff costs increase the minimum. */
	PMON_PREDICTED, /**< Recurring interrupt would shorten the useful wait. */
	PMON_RETAIN, /**< Requested a retained wait. */
	PMON_REASONS
};

#ifdef CONFIG_JANUS_POWER_STATS
/**
 * @brief Record one policy decision. No timers or I/O.
 * @param reason Decisive condition.
 * @param deadline_us Time to the kernel deadline, saturated at UINT32_MAX.
 * @param budget_us Estimate after taking recurring interrupts into account.
 * @param minimum_us Required retained residency before adding exit time.
 * @param penalty Backoff exponent.
 */
void pmon_choice(enum pmon_reason reason, uint32_t deadline_us, uint32_t budget_us,
		 uint32_t minimum_us, uint8_t penalty);

/**
 * @brief Compare the measured wait with the estimate at entry.
 * @param deep True if the retained handoff succeeded.
 * @param handoff_us Measured preparation and recovery time.
 * @param slept_us Time in either wait, zero for a pending interrupt.
 */
void pmon_outcome(bool deep, uint32_t handoff_us, uint32_t slept_us);
#endif
#endif
