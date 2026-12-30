/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The haptics service's backend, in zephyr/haptics_hw.c: the vibration motor through Zephyr's
 * haptics interface, the devicetree's "vibrator" with the gpio-erm driver. haptics_hw_ready()
 * from any thread, the rest on the system work queue only.
 */
#ifndef SERVICES_HAPTICS_HAPTICS_HW_H
#define SERVICES_HAPTICS_HAPTICS_HW_H

#include <stdbool.h>

/* Whether the board has the motor, its driver built and its device ready */
bool haptics_hw_ready(void);

/*
 * Run the motor until haptics_hw_stop(), or until the driver's own max-on-ms limit: 0, or a
 * negative errno, the motor then maybe running all the same. Only once haptics_hw_ready().
 */
int haptics_hw_start(void);

/*
 * Stop the motor: 0, or a negative errno, the motor then maybe still running. The driver drops
 * its max-on-ms limit before it switches the output, so after a failure nothing else stops it.
 */
int haptics_hw_stop(void);

/*
 * A pulse of pattern started, pattern a string that lives for good: logged when the motor is
 * simulated, on an emulated GPIO, and not on a watch.
 */
void haptics_hw_started(const char *pattern);

#endif /* SERVICES_HAPTICS_HAPTICS_HW_H */
