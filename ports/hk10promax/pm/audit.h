/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Optional hardware snapshots at existing transitions.
 */

#ifndef JANUS_HK10_PM_AUDIT_H
#define JANUS_HK10_PM_AUDIT_H

struct sf32lb_wake;

enum phase {
	ACTIVE,
	BLANK,
	ENTRY,
	EXIT,
	FRAME,
	PHASES
};

#ifdef CONFIG_JANUS_STANDBY_AUDIT
void pm_capture(enum phase phase);
void pm_audit_wake(const struct sf32lb_wake *wake);
#else
#define pm_capture(phase)   ((void)0)
#define pm_audit_wake(wake) ((void)0)
#endif

#endif
