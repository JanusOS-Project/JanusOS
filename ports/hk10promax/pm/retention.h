/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Screen retained waits after a failed handoff.
 */

#ifndef JANUS_HK10_PM_RETENTION_H
#define JANUS_HK10_PM_RETENTION_H

#include <stdbool.h>
#include <zephyr/pm/pm.h>

#ifdef CONFIG_SF32LB52X_DEEP_SLEEP
void pm_retention_init(void);
bool pm_retention_ok(void);
#ifdef CONFIG_JANUS_POWER_STATS
void pm_prepare(enum pm_state state);
struct sf32lb_wake;
void pm_verify(const struct sf32lb_wake *wake);
#endif
#else
#define pm_retention_init() ((void)0)
#endif

#endif
