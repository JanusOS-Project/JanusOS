/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * What the files of the OSAL contract tests share: the checks, the priorities and stack size
 * the threads use, the helpers more than one group needs, and one function per group.
 *
 * Flags and counters shared with other threads are not volatile: their address is handed to
 * the kernel, so the compiler cannot keep them in a register across an osal call, and the
 * runner only reads them after one.
 */
#ifndef TESTS_OSAL_HARNESS_H
#define TESTS_OSAL_HARNESS_H

#include "../common/tick.h"
#include "osal/osal.h"

#include <stdio.h>

#define RUNNER_PRIO 10
#define HIGH_PRIO   5
#define LOW_PRIO    20
#define STACK_SIZE  (8 * 1024)

extern int test_failures;

#define CHECK(cond)                                                              \
	do {                                                                     \
		if (!(cond)) {                                                   \
			printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
			test_failures++;                                         \
		}                                                                \
	} while (0)

#define CHECK_EQ(a, b)                                                                            \
	do {                                                                                      \
		long long a_ = (long long)(a), b_ = (long long)(b);                               \
		if (a_ != b_) {                                                                   \
			printf("  FAIL %s:%d: %s == %s (%lld != %lld)\n", __FILE__, __LINE__, #a, \
			       #b, a_, b_);                                                       \
			test_failures++;                                                          \
		}                                                                                 \
	} while (0)

/* Creates a thread that must be created */
void spawn(const char *name, void (*entry)(void *), void *arg, osal_prio_t prio);
/* osal_thread_foreach() callback: stores the calling thread's name where user points */
void find_current(const char *name, bool is_current, void *user);

void test_kernel_and_time(void);
void test_threads(void);
void test_priority_order(void);
void test_mutex(void);
void test_sem(void);
void test_queue(void);
void test_event(void);
void test_timer(void);
void test_work(void);
void test_irq_and_memory(void);
void test_aligned_memory(void);
/* Run only where threads are preempted (main.c), but built everywhere */
void test_reaper(void);

#endif /* TESTS_OSAL_HARNESS_H */
