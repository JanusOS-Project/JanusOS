/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * What the test knows of the processor's sleep, see sleep.c.
 */
#ifndef TESTS_HEART_SENSOR_SLEEP_H
#define TESTS_HEART_SENSOR_SLEEP_H

/* How often the processor had nothing to do: each but the first is after a wake-up */
extern volatile unsigned int sleeps;

#endif
