/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * What the files of the runtime tests share: the checks, the priorities and stack size the
 * threads use, and one function per group.
 *
 * Flags and counters shared with other threads are not volatile: their address is handed to
 * the kernel, so the compiler cannot keep them in a register across a call, and the runner
 * only reads them after one.
 */
#ifndef TESTS_RUNTIME_HARNESS_H
#define TESTS_RUNTIME_HARNESS_H

#include "../common/tick.h"
#include "datacenter/datacenter.h"
#include "osal/osal.h"
#include "runtime/isolation/syscall.h"
#include "runtime/isolation/thread.h"

#include <stdio.h>

#define RUNNER_PRIO 10
#define HIGH_PRIO   5
#define LOW_PRIO    20
#define STACK_SIZE  (8 * 1024)

extern int test_failures;

/*
 * The topics of the test apps, in the datacenter's table: "tapp" has tapp/main and its event
 * topic tapp/ui; "other" has other/main and other/ui. The rest are wrong for an app: tapp/a/b
 * has a '/' in its short name, tapp/raw is an event topic of another size than struct
 * rtm_event.
 */
struct test_main {
	int32_t count;
};

extern const struct dc_topic t_main, t_ui, t_other, t_other_ui, t_nested, t_raw;

/* The app thread named name, while it has not been reclaimed; NULL if there is none */
rtm_thread_t app_thread(const char *name);
/* The most of the system call stack the app thread named name has used, printed as what */
void print_call_stack(const char *name, const char *what);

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

/*
 * The system calls of call_handler(): add returns the sum of its arguments; sleep blocks for
 * its first argument in ms; read returns the sum of the bytes at its first argument, as many as
 * its second; write stores its second argument as a uint32_t at its first
 */
#define CALL_ADD   1
#define CALL_SLEEP 2
#define CALL_READ  3
#define CALL_WRITE 4

/* The number of the last call call_handler() got */
extern uint32_t call_nr;
int call_handler(uint32_t nr, const uintptr_t args[RTM_SYSCALL_ARGS]);

void test_domain(void);
void test_syscall(void);
void test_restricted(void);
void test_user_copy(void);
void test_user_str(void);
void test_kill(void);
void test_stack_used(void);
void test_thread_queries(void);
void test_app_config(void);
void test_app_return(void);
void test_app_kill(void);
void test_app_kill_in_call(void);
void test_app_callers(void);
void test_app_calls(void);
void test_app_suspend(void);
void test_app_suspend_in_call(void);
void test_abi(void);
void test_app_topics(void);
void test_publish(void);
void test_wait(void);
#ifdef CONFIG_USERSPACE
void test_no_heap(void);
void test_fault(void);
void test_app_fault(void);
#endif
void test_app_turns(void);
void test_service_turns(void);

/* Whether rtm_thread_create() made a thread before osal_kernel_start(), which it must not */
extern bool created_before_start;
/* What rtm_thread_init() returned before osal_kernel_start(), where it must fail */
extern int init_before_start;
/* What rtm_init() returned before osal_kernel_start(), where it must fail as well */
extern int rtm_init_before_start;

#endif /* TESTS_RUNTIME_HARNESS_H */
