/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * What the files of the Zephyr backend share: the objects behind the handles that more than one
 * file looks into, and the helpers between them. Private to the backend.
 *
 * OSAL priority p runs at Zephyr preemptible priority p + 1. That keeps the thread that runs
 * timer callbacks at 0, above every OSAL thread. The thread that reclaims ended threads runs at
 * OSAL priority 25: apps may only be given 26 to 31, so one that never blocks cannot starve it.
 *
 * Timeouts become absolute tick deadlines: a relative Zephyr timeout waits one tick more than
 * asked, so that it never ends early, while the OSAL contract counts whole ticks from now.
 */
#ifndef OSAL_ZEPHYR_INTERNAL_H
#define OSAL_ZEPHYR_INTERNAL_H

#include "osal/osal.h"

#include <zephyr/kernel.h>
#include <zephyr/sys/dlist.h>

#include <stdint.h>

#define PRIO_OFFSET 1
#define TIMER_PRIO  0
#define REAPER_PRIO (25 + PRIO_OFFSET)

struct osal_workq {
	/* Limit 1: one pending wakeup is enough for the thread to look at the lists again */
	struct k_sem wake;
	struct k_spinlock lock;
	/* Items due now, in the order they became due */
	sys_dlist_t queued;
	/* Items waiting for their due tick, earliest first */
	sys_dlist_t delayed;
};

/* The work queues osal runs timer callbacks and reclaims ended threads on (kernel.c) */
extern struct osal_workq *osalz_timer_q;
extern struct osal_workq *osalz_reaper_q;

/* OSAL timeout in milliseconds to a Zephyr one: whole ticks from the current tick */
static inline k_timeout_t osalz_timeout(uint32_t timeout_ms)
{
	if (timeout_ms == OSAL_WAIT_FOREVER)
		return K_FOREVER;
	if (timeout_ms == OSAL_NO_WAIT)
		return K_NO_WAIT;
	return K_TIMEOUT_ABS_TICKS(k_uptime_ticks() + k_ms_to_ticks_ceil64(timeout_ms));
}

/* thread.c */
osal_thread_t osalz_thread_create(const char *name, void (*entry)(void *), void *arg,
				  size_t stack_bytes, int zprio);
void osalz_threads_start(void);

/* workq.c */
void osalz_workq_init(struct osal_workq *q);
void osalz_workq_entry(void *arg);

#endif /* OSAL_ZEPHYR_INTERNAL_H */
