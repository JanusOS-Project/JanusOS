/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Load test: a catalog of generated apps, copies of the built-in ones under names of their own,
 * that is launched, used and ended app by app in the running system.
 */

#ifndef TEST_LIFECYCLE_H
#define TEST_LIFECYCLE_H
/*
 * Generate the apps and register them instead of the built-in catalog, before wm starts. Zero, or
 * not zero if one step of it failed.
 */
int lifecycle_register(void);
/*
 * Do the next step if it is due, in each turn of the gui thread's loop. Zero while running,
 * positive on success, negative on failure.
 */
int lifecycle_step(void);
#endif
