/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief JBM's start, from main(): what turned the watch on and the parts the board defers, then
 * the boot's decision on a thread of its own, the start's, which starts JanusOS without a word when
 * nothing is wrong and opens the menu else (start.c).
 */
#ifndef JBM_START_START_H
#define JBM_START_START_H

#include <stdint.h>

/**
 * @brief First thing as JBM starts, with hwinfo's reset cause, read before the log RAM's start
 * clears it: the keys watched, a wake-up that is not to turn the watch on off again
 * (power_on_check()), the parts the board defers brought up, the motor run once as the watch is
 * turned on.
 *
 * @param cause hwinfo's reset cause.
 */
void start_power_on(uint32_t cause);

/**
 * @brief Find the regions, set the charger up on a watch JBM has taken over, and start the start's
 *        thread, and the restore's. The screen stays off until the start has something to show.
 *
 * @return 0, or a negative errno.
 */
int start_begin(void);

#endif /* JBM_START_START_H */
