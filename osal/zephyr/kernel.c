// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * OSAL backend for Zephyr: starting the kernel.
 */
#include "internal.h"

#include <zephyr/version.h>

#define TIMER_STACK  2048
#define REAPER_STACK 1024

BUILD_ASSERT(CONFIG_NUM_PREEMPT_PRIORITIES > OSAL_PRIO_LOWEST + PRIO_OFFSET,
	     "CONFIG_NUM_PREEMPT_PRIORITIES must leave room for the timer thread and every OSAL "
	     "priority");
BUILD_ASSERT(CONFIG_SYS_CLOCK_TICKS_PER_SEC == 1000,
	     "OSAL times are in milliseconds and must be whole ticks");

struct osal_workq *osalz_timer_q;
struct osal_workq *osalz_reaper_q;

void osal_kernel_init(void)
{
	/* Zephyr is up before main(); only our own service threads are left to make */
	osalz_timer_q = osal_malloc(sizeof(*osalz_timer_q));
	osalz_reaper_q = osal_malloc(sizeof(*osalz_reaper_q));
	if (osalz_timer_q == NULL || osalz_reaper_q == NULL)
		k_panic();
	/* Ready now, so timers can be armed before osal_kernel_start() */
	osalz_workq_init(osalz_timer_q);
	osalz_workq_init(osalz_reaper_q);
}

void osal_kernel_start(void)
{
	if (osalz_thread_create("osal_timer", osalz_workq_entry, osalz_timer_q, TIMER_STACK,
				TIMER_PRIO) == NULL ||
	    osalz_thread_create("osal_reaper", osalz_workq_entry, osalz_reaper_q, REAPER_STACK,
				REAPER_PRIO) == NULL)
		k_panic();

	osalz_threads_start();

	/* The contract says this never returns; main() is just one more thread to Zephyr */
	for (;;)
		k_sleep(K_FOREVER);
}

const char *osal_kernel_name(void)
{
	return "Zephyr " KERNEL_VERSION_STRING;
}
