// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * OSAL contract tests: the reaper reclaims ended threads while a thread at the lowest
 * priority, where apps run, never blocks. Only where threads are preempted: elsewhere the
 * spinning thread would stop everything. What is reclaimed is told by osal_heap_used(), which
 * counts every thread's stack and object.
 */
#include "harness.h"

#include <stdatomic.h>

static atomic_bool s_stop;

/* Busy: nothing in the loop blocks */
static void spin(void *arg)
{
	(void)arg;
	while (!atomic_load(&s_stop))
		;
}

static void just_return(void *arg)
{
	(void)arg;
}

void test_reaper(void)
{
	size_t base, spinning;

	atomic_store(&s_stop, false);
	base = osal_heap_used();
	spawn("spin", spin, NULL, OSAL_PRIO_LOWEST);
	spinning = osal_heap_used();
	CHECK(spinning > base);

	/* It ends as soon as the runner blocks, and the spinner then has the CPU */
	spawn("short", just_return, NULL, LOW_PRIO);
	osal_sleep_ms(10);
	CHECK_EQ(osal_heap_used(), spinning);

	atomic_store(&s_stop, true);
	osal_sleep_ms(10);
	CHECK_EQ(osal_heap_used(), base);
}
