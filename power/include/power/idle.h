/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Budget transition time against each predicted interval.
 */
/**
 * @file
 * @brief Retry timing, looks at a refused state and transition cost for idle-state selection.
 */
#ifndef JANUS_POWER_IDLE_H
#define JANUS_POWER_IDLE_H

#include <stdint.h>
#include <stdbool.h>

/** Reconsider a failed one-shot on a later, unrelated kernel wake.
 * No retry timer. Keep SysTick running while hardware settles. */
struct idle_retry {
	uint32_t failed_at;
	bool waiting;
};

/**
 * @brief Test whether to retry an unarmed timer and consume an expired delay.
 * @param retry State from the last attempt.
 * @param now Wrapping uptime in milliseconds.
 * @return True if another attempt is allowed.
 */
static inline bool idle_can_arm(struct idle_retry *retry, uint32_t now)
{
	if (retry->waiting && now - retry->failed_at < 100)
		return false;
	retry->waiting = false;
	return true;
}

/** Shortest ordinary wait before another look at a refused state, in microseconds. */
#define IDLE_RECHECK_FIRST_US 10000U
/** Longest such wait, in microseconds. */
#define IDLE_RECHECK_LAST_US 1000000U

/** Looks at a deeper state which a busy part of the chip refuses, without telling when it ends.
 * Zero-initialized before first use and after each wait in the deeper state. */
struct idle_recheck {
	uint32_t wait_us; /**< Bound of the last wait, zero before the first. */
	bool expired; /**< That wait lasted until its bound. */
	bool declined; /**< The state was entered and refused. Wait before the next attempt. */
};

/**
 * @brief Take the bound of the next ordinary wait. It doubles after a wait that reached it.
 * @param recheck State since the last wait in the deeper state.
 * @return Bound for the wait in microseconds.
 */
static inline uint32_t idle_recheck_us(struct idle_recheck *recheck)
{
	if (!recheck->wait_us)
		recheck->wait_us = IDLE_RECHECK_FIRST_US;
	else if (recheck->expired && recheck->wait_us < IDLE_RECHECK_LAST_US / 2)
		recheck->wait_us *= 2;
	else if (recheck->expired)
		recheck->wait_us = IDLE_RECHECK_LAST_US;
	recheck->expired = false;
	recheck->declined = false;
	return recheck->wait_us;
}

/** Smoothed transition duration and bounded early-wake history. */
struct idle_cost {
	uint32_t overhead_us;
	uint8_t penalty;
};

/**
 * @brief Record one attempted retained wait.
 * @param cost Rolling estimate, zero-initialized before first use.
 * @param overhead_us Entry and exit time, or zero if unavailable.
 * @param slept_us Measured wait, or zero for an abort.
 */
static inline void idle_observe(struct idle_cost *cost, uint32_t overhead_us, uint32_t slept_us)
{
	if (slept_us && overhead_us > 0 && overhead_us <= 100000) {
		if (!cost->overhead_us)
			cost->overhead_us = overhead_us;
		else
			cost->overhead_us = (cost->overhead_us * 7 + overhead_us + 4) / 8;
	}
	if (!slept_us || slept_us < cost->overhead_us * 2) {
		if (cost->penalty < 3)
			cost->penalty++;
	} else if (cost->penalty) {
		cost->penalty--;
	}
}

/**
 * @brief Bound the residency requirement after a burst of short waits.
 * @param cost Current estimate.
 * @param floor_us Minimum residency from the board description.
 * @param ratio Required multiples of transition time, between 2 and 100.
 * @return Minimum time in microseconds, excluding exit latency.
 */
static inline uint32_t idle_min_us(const struct idle_cost *cost, uint32_t floor_us, uint32_t ratio)
{
	uint32_t estimated = cost->overhead_us * ratio;
	uint32_t base = estimated > floor_us ? estimated : floor_us;
	if (floor_us >= 500000)
		return floor_us;
	if (base >= (500000U >> cost->penalty))
		return 500000;
	return base << cost->penalty;
}

/**
 * @brief Check that both residency and exit fit in the same window.
 * @param budget_us Earlier of the actual deadline and a predicted interrupt.
 * @param minimum_us Required time in the target state.
 * @param exit_us Time reserved for waking up.
 * @return True when there is enough time without wrapping the sum.
 */
static inline bool idle_fits(uint32_t budget_us, uint32_t minimum_us, uint32_t exit_us)
{
	return budget_us >= exit_us && budget_us - exit_us >= minimum_us;
}

#endif
