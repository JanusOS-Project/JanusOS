// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * OSAL contract tests: the runner, and the helpers the groups share.
 *
 * OSAL timing tests use QEMU instruction counting. The reaper test requires preemption.
 */
#include "harness.h"

#include <stdlib.h>

int test_failures;

void spawn(const char *name, void (*entry)(void *), void *arg, osal_prio_t prio)
{
	osal_thread_t t = osal_thread_create(name, entry, arg, STACK_SIZE, prio);

	CHECK(t != NULL);
}

void find_current(const char *name, bool is_current, void *user)
{
	if (is_current)
		*(const char **)user = name;
}

static void run(const char *name, void (*fn)(void))
{
	int before = test_failures;
	uint32_t t0 = osal_time_ms();

	fn();
	printf("%s - %s (at %u ms, took %u ms)\n", test_failures == before ? "ok" : "not ok", name,
	       (unsigned int)t0, (unsigned int)(osal_time_ms() - t0));
}

static void runner(void *arg)
{
	(void)arg;

	run("kernel and time", test_kernel_and_time);
	run("threads", test_threads);
	run("priority order", test_priority_order);
	run("mutex", test_mutex);
	run("semaphore", test_sem);
	run("queue", test_queue);
	run("event flags", test_event);
	run("timer", test_timer);
	run("work queues", test_work);
	run("irq and memory", test_irq_and_memory);
	run("aligned memory", test_aligned_memory);
	run("reaper above apps", test_reaper);

	printf("%d failure(s)\n", test_failures);
	exit(test_failures == 0 ? 0 : 1);
}

int main(void)
{
	osal_kernel_init();
	if (osal_thread_create("runner", runner, NULL, STACK_SIZE, RUNNER_PRIO) == NULL) {
		printf("cannot create the runner thread\n");
		return 1;
	}
	osal_kernel_start();
	return 1;
}
