/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The time service's backend: the real-time clock, which keeps UTC. Implemented in
 * zephyr/rtc.c, on the devicetree's rtc alias. Only called on the system work queue.
 */
#ifndef SERVICES_TIME_TIME_RTC_H
#define SERVICES_TIME_TIME_RTC_H

#include <stdint.h>

/* The clock was never set: a new board, one that lost power, or a simulator */
#define TIME_RTC_UNSET (-2)

/* A concurrent update is still settling. Retry from the service queue. */
#define TIME_RTC_BUSY (-3)

/*
 * Read the clock: seconds since 1970-01-01 00:00 UTC into *utc_s, and the milliseconds past that
 * second into *ms (0 from a clock that does not count them). 0, TIME_RTC_UNSET, TIME_RTC_BUSY
 * or -1 on a persistent failure.
 */
int time_rtc_read(int64_t *utc_s, uint32_t *ms);

/* Set the clock to utc_s, at the start of that second: 0, or -1 */
int time_rtc_write(int64_t utc_s);

#endif /* SERVICES_TIME_TIME_RTC_H */
