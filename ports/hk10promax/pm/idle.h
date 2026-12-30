/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Board inputs to the Zephyr idle policy.
 */

#ifndef JANUS_HK10_PM_IDLE_H
#define JANUS_HK10_PM_IDLE_H

#include <zephyr/pm/pm.h>

#include <stdbool.h>

struct sf32lb_wake;

/* Close the gate while measuring the active clock. Reopen only on success. */
void board_idle_enable(bool available);

/* Zephyr PM exit notifier, with interrupts locked. */
void board_idle_observe(enum pm_state state, const struct sf32lb_wake *wake);

/* Whether the last wait bounded by sf32lb_pm_limit_wait() was for the low core, and not for
 * another refusal of the retained state. With interrupts locked. */
bool board_idle_awaits_radio(void);

#endif
