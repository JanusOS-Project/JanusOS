/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Conservative cost estimates for recurring interrupt sources.
 */

/**
 * @file
 * @brief Learn a recurring interrupt without scheduling a wake.
 */
#ifndef JANUS_POWER_FORECAST_H
#define JANUS_POWER_FORECAST_H

#include <stdbool.h>
#include <stdint.h>

/** One independent event stream, initialized to zero. */
struct power_cadence {
	uint32_t last_ms; /**< Wrapping uptime at the last event. */
	uint16_t period_ms; /**< Filtered period. Zero while unknown. */
	uint8_t matches; /**< Consecutive consistent intervals, capped at three. */
	bool started; /**< The previous timestamp is valid. */
};

/**
 * @brief Observe one actual interrupt on the same source.
 * @param stream Previous observations.
 * @param now_ms Estimated delivery time in wrapping uptime milliseconds.
 */
static inline void power_observe_irq(struct power_cadence *stream, uint32_t now_ms)
{
	uint32_t gap = now_ms - stream->last_ms;
	uint32_t period = stream->period_ms;
	uint32_t jitter = 2 + period / 8;

	stream->last_ms = now_ms;
	if (!stream->started || gap < 8 || gap > 2000) {
		stream->started = true;
		stream->matches = 0;
		stream->period_ms = 0;
	} else if (!period || gap + jitter < period || gap > period + jitter) {
		stream->matches = 1;
		stream->period_ms = gap;
	} else {
		if (stream->matches < 3)
			stream->matches++;
		stream->period_ms = (3 * period + gap + 2) / 4;
	}
}

/**
 * @brief Limit a residency estimate using a recent periodic source.
 *
 * Ignore isolated events, expired patterns and deadlines much longer
 * than an active producer's cadence. A stopped producer must not hold
 * the next long idle interval in a shallow state. Never arm an alarm
 * with the result.
 *
 * @param stream Period observations for one source.
 * @param now_ms Wrapping uptime in milliseconds.
 * @param limit_us Maximum interval allowed by existing deadlines.
 * @return Conservative interval in microseconds for cost comparisons.
 */
static inline uint32_t power_irq_budget(const struct power_cadence *stream, uint32_t now_ms,
					uint32_t limit_us)
{
	uint32_t age = now_ms - stream->last_ms;
	uint32_t period = stream->period_ms;
	uint32_t margin = 2 + period / 8;
	uint32_t left;

	if (stream->matches < 3 || age > period + margin || limit_us > 3000 * period)
		return limit_us;
	left = age + margin >= period ? 0 : (period - age - margin) * 1000;
	return left < limit_us ? left : limit_us;
}

#endif
