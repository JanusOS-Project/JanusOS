/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * What the time service tells the other services of its clock beyond time/clock: whether to
 * believe it. On the system work queue only.
 */
#ifndef SERVICES_TIME_CLOCK_H
#define SERVICES_TIME_CLOCK_H

#include <stdbool.h>
#include <stdint.h>

/*
 * How many times the clock was set in this session, as of the time/clock published last: a
 * subscriber that finds another number than before has the first one after the change.
 */
uint32_t time_sets(void);

/*
 * Whether the RTC had no time at the start of this session, as after an empty battery, and nobody
 * has set the clock since: it then goes on from CONFIG_JANUS_TIME_DEFAULT_EPOCH, a time like any
 * other to look at.
 */
bool time_unset(void);

#endif /* SERVICES_TIME_CLOCK_H */
