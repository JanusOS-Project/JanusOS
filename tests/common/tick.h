/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Where a test that checks a time to the millisecond starts to measure.
 */
#ifndef TESTS_COMMON_TICK_H
#define TESTS_COMMON_TICK_H

#include "osal/osal.h"

/*
 * The uptime, just after it went on. A call takes a few us itself, and measured from any other
 * point it seems to take 1 ms more whenever the uptime goes on in those.
 */
static inline uint32_t test_next_tick(void)
{
	uint32_t before = osal_time_ms(), now;

	do {
		now = osal_time_ms();
	} while (now == before);
	return now;
}

#endif /* TESTS_COMMON_TICK_H */
