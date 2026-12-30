// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * App threads: making them, what they may do, their end, killing them, how much of their
 * stacks they used, what can be asked of them, and that they get no kernel heap.
 */
#include "harness.h"

#include "runtime/isolation/domain.h"
#include "runtime/isolation/thread.h"

#include <zephyr/kernel.h>

#include <string.h>

/*
 * All an app thread of the test touches besides its stack: one block of its domain. The
 * alignment makes its size a multiple of RTM_DOMAIN_ALIGN as well.
 */
struct user_block {
	uint32_t runs;
	int32_t sum;
	uint32_t slept;
	uint32_t done;
	uintptr_t obj;
} __attribute__((aligned(RTM_DOMAIN_ALIGN)));

static struct user_block s_user;

/* Runs as an app thread: makes a call, sleeps in one, and sleeps by itself */
static void user_entry(void *arg)
{
	struct user_block *b = arg;
	uint32_t t0;

	b->runs++;
	b->sum = rtm_syscall(CALL_ADD, 1, 2, 3, 4);
	t0 = test_next_tick();
	rtm_syscall(CALL_SLEEP, 5, 0, 0, 0);
	osal_sleep_ms(5);
	b->slept = osal_time_ms() - t0;
	b->done = 1;
}

/* Runs as an app thread: returns at once */
static void user_returns(void *arg)
{
	struct user_block *b = arg;

	b->done = 1;
}

/*
 * A domain may be deleted once its threads have ended, before the reaper has reclaimed them. A
 * domain made meanwhile is not at its address, so it cannot be taken for it.
 */
static void check_deleted_before_reclaimed(void)
{
	rtm_domain_t d, d2;

	memset(&s_user, 0, sizeof(s_user));
	d = rtm_domain_create();
	CHECK(d != NULL);
	if (d == NULL)
		return;
	CHECK_EQ(rtm_domain_add(d, &s_user, sizeof(s_user), RTM_MEM_WRITE), RTM_OK);
	/*
	 * Higher priority: it has returned before the create does; the reaper is below the runner
	 */
	CHECK(rtm_thread_create(d, "returns", user_returns, &s_user, STACK_SIZE, HIGH_PRIO) !=
	      NULL);
	CHECK_EQ(s_user.done, 1);
	CHECK_EQ(rtm_domain_delete(d), RTM_OK);
	d2 = rtm_domain_create();
	CHECK(d2 != NULL);
	CHECK(d2 != d);
	osal_sleep_ms(1);
	CHECK_EQ(rtm_domain_delete(d2), RTM_OK);
}

void test_restricted(void)
{
	rtm_domain_t d;

	CHECK(!created_before_start);
	CHECK_EQ(init_before_start, RTM_EINVAL);
	d = rtm_domain_create();
	CHECK(d != NULL);
	if (d == NULL)
		return;
	CHECK_EQ(rtm_domain_add(d, &s_user, sizeof(s_user), RTM_MEM_WRITE), RTM_OK);
	rtm_syscall_set_handler(call_handler);

	/* The first group to make app threads: none until rtm_thread_init() */
	CHECK(rtm_thread_create(d, "user", user_entry, &s_user, STACK_SIZE, HIGH_PRIO) == NULL);
	CHECK_EQ(s_user.runs, 0);
	CHECK_EQ(rtm_thread_init(), RTM_OK);
	CHECK_EQ(rtm_thread_init(), RTM_OK);

	CHECK(rtm_thread_create(NULL, "user", user_entry, &s_user, STACK_SIZE, HIGH_PRIO) == NULL);
	CHECK(rtm_thread_create(d, "user", NULL, &s_user, STACK_SIZE, HIGH_PRIO) == NULL);
	CHECK(rtm_thread_create(d, "user", user_entry, &s_user, 0, HIGH_PRIO) == NULL);
	CHECK(rtm_thread_create(d, "user", user_entry, &s_user, STACK_SIZE, OSAL_PRIO_COUNT) ==
	      NULL);

	/* Higher priority: runs up to its first sleep before the create returns */
	CHECK(rtm_thread_create(d, "user", user_entry, &s_user, STACK_SIZE, HIGH_PRIO) != NULL);
	CHECK_EQ(s_user.runs, 1);
	CHECK_EQ(s_user.sum, 10);
	CHECK_EQ(s_user.done, 0);
	CHECK_EQ(rtm_domain_delete(d), RTM_EINVAL);

	osal_sleep_ms(20);
	CHECK_EQ(s_user.done, 1);
	CHECK_EQ(s_user.slept, 10);
	/* It has ended, though it may not have been reclaimed yet */
	CHECK_EQ(rtm_domain_delete(d), RTM_OK);
	rtm_syscall_set_handler(NULL);

	check_deleted_before_reclaimed();
}

/* Two app threads of one domain, one block each */
struct kill_block {
	uint32_t count;
	uint32_t after;
} __attribute__((aligned(RTM_DOMAIN_ALIGN)));

static struct kill_block s_kill[2];

/* Runs as an app thread: counts once a millisecond, forever */
static void user_counter(void *arg)
{
	struct kill_block *b = arg;

	for (;;) {
		b->count++;
		osal_sleep_ms(1);
	}
}

/* Runs as an app thread: blocks in a call for 10 ms, then notes that it came back */
static void user_caller(void *arg)
{
	struct kill_block *b = arg;

	rtm_syscall(CALL_SLEEP, 10, 0, 0, 0);
	b->after = 1;
}

void test_kill(void)
{
	rtm_thread_t counter, caller;
	rtm_domain_t d;
	uint32_t count;

	memset(s_kill, 0, sizeof(s_kill));
	d = rtm_domain_create();
	CHECK(d != NULL);
	if (d == NULL)
		return;
	CHECK_EQ(rtm_domain_add(d, s_kill, sizeof(s_kill), RTM_MEM_WRITE), RTM_OK);
	rtm_syscall_set_handler(call_handler);

	CHECK_EQ(rtm_thread_kill(NULL), RTM_EINVAL);

	/* Killed in its own code: at once */
	counter = rtm_thread_create(d, "counter", user_counter, &s_kill[0], STACK_SIZE, HIGH_PRIO);
	CHECK(counter != NULL);
	osal_sleep_ms(5);
	CHECK_EQ(rtm_thread_kill(counter), RTM_OK);
	count = s_kill[0].count;
	CHECK(count >= 4);
	CHECK_EQ(rtm_thread_kill(counter), RTM_OK);
	osal_sleep_ms(5);
	CHECK_EQ(s_kill[0].count, count);

	/* Killed inside a call: as the call returns, which delays the end */
	caller = rtm_thread_create(d, "caller", user_caller, &s_kill[1], STACK_SIZE, HIGH_PRIO);
	CHECK(caller != NULL);
	osal_sleep_ms(2);
	CHECK_EQ(rtm_thread_kill(caller), RTM_OK);
	CHECK_EQ(rtm_domain_delete(d), RTM_EINVAL);
	osal_sleep_ms(10);
	CHECK_EQ(s_kill[1].after, 0);
	CHECK_EQ(rtm_domain_delete(d), RTM_OK);

	rtm_syscall_set_handler(NULL);
}

struct stack_block {
	uint8_t bytes[16];
	int32_t sum;
	uint32_t done;
} __attribute__((aligned(RTM_DOMAIN_ALIGN)));

static struct stack_block s_stack_block;

/* Runs as an app thread: makes a call, then waits to be measured and killed */
static void user_measured(void *arg)
{
	struct stack_block *b = arg;

	b->sum = rtm_syscall(CALL_READ, (uintptr_t)b->bytes, sizeof(b->bytes), 0, 0);
	b->done = 1;
	for (;;)
		osal_sleep_ms(1000);
}

void test_stack_used(void)
{
	size_t stack = 0, call_stack = 0;
	rtm_thread_t t;
	rtm_domain_t d;

	d = rtm_domain_create();
	CHECK(d != NULL);
	if (d == NULL)
		return;
	CHECK_EQ(rtm_domain_add(d, &s_stack_block, sizeof(s_stack_block), RTM_MEM_WRITE), RTM_OK);
	rtm_syscall_set_handler(call_handler);

	t = rtm_thread_create(d, "measured", user_measured, &s_stack_block, STACK_SIZE, HIGH_PRIO);
	CHECK(t != NULL);
	CHECK_EQ(s_stack_block.done, 1);
	CHECK_EQ(rtm_thread_stack_used(NULL, &stack, &call_stack), RTM_EINVAL);
	CHECK_EQ(rtm_thread_stack_used(t, NULL, &call_stack), RTM_EINVAL);
	CHECK_EQ(rtm_thread_stack_used(t, &stack, NULL), RTM_EINVAL);
	CHECK_EQ(rtm_thread_stack_used(t, &stack, &call_stack), RTM_OK);
	/*
	 * Some of each is used, and nowhere near all: measuring a stack that was not filled would
	 * give all of it. The call's buffer alone is 16 bytes; without userspace the calls run on
	 * the thread's own stack.
	 */
	CHECK(stack > 0 && stack < STACK_SIZE / 2);
#ifdef CONFIG_USERSPACE
	CHECK(call_stack > 16 && call_stack < CONFIG_PRIVILEGED_STACK_SIZE / 2);
#else
	CHECK_EQ(call_stack, 0);
#endif

	CHECK_EQ(rtm_thread_kill(t), RTM_OK);
	CHECK_EQ(rtm_domain_delete(d), RTM_OK);
	rtm_syscall_set_handler(NULL);
}

/* What the handler and the end handler saw of an app thread */
static struct {
	rtm_thread_t self;
	rtm_thread_t ended;
	rtm_domain_t ended_domain;
	bool ended_alive;
} s_seen;

#define CALL_SELF 100

static int self_handler(uint32_t nr, const uintptr_t args[RTM_SYSCALL_ARGS])
{
	(void)args;
	if (nr != CALL_SELF)
		return RTM_ENOSYS;
	s_seen.self = rtm_thread_self();
	return RTM_OK;
}

static void on_end(rtm_thread_t t)
{
	s_seen.ended = t;
	s_seen.ended_domain = rtm_thread_domain(t);
	s_seen.ended_alive = rtm_thread_alive(t);
}

/* Runs as an app thread: has its handler look at it, sleeps, and returns */
static void user_queried(void *arg)
{
	struct user_block *b = arg;

	b->sum = rtm_syscall(CALL_SELF, 0, 0, 0, 0);
	osal_sleep_ms(10);
	b->done = 1;
}

void test_thread_queries(void)
{
	rtm_thread_t t;
	rtm_domain_t d;

	memset(&s_user, 0, sizeof(s_user));
	memset(&s_seen, 0, sizeof(s_seen));
	d = rtm_domain_create();
	CHECK(d != NULL);
	if (d == NULL)
		return;
	CHECK_EQ(rtm_domain_add(d, &s_user, sizeof(s_user), RTM_MEM_WRITE), RTM_OK);
	rtm_syscall_set_handler(self_handler);
	rtm_thread_set_end_handler(on_end);

	CHECK(rtm_thread_self() == NULL);
	/* Higher priority: makes its call before the create returns */
	t = rtm_thread_create(d, "queried", user_queried, &s_user, STACK_SIZE, HIGH_PRIO);
	CHECK(t != NULL);
	if (t == NULL)
		goto out;
	CHECK_EQ(s_user.sum, RTM_OK);
	CHECK(s_seen.self == t);
	CHECK(rtm_thread_domain(t) == d);
	CHECK(rtm_thread_alive(t));
	CHECK(s_seen.ended == NULL);

	/* It returns at 10 ms, and is reclaimed right after: the handler sees it ended */
	osal_sleep_ms(20);
	CHECK_EQ(s_user.done, 1);
	CHECK(s_seen.ended == t);
	CHECK(s_seen.ended_domain == d);
	CHECK(!s_seen.ended_alive);
	CHECK_EQ(rtm_domain_delete(d), RTM_OK);

	/* Deleted before its thread is reclaimed: the handler is still told that domain */
	memset(&s_seen, 0, sizeof(s_seen));
	d = rtm_domain_create();
	CHECK(d != NULL);
	if (d == NULL)
		goto out;
	CHECK_EQ(rtm_domain_add(d, &s_user, sizeof(s_user), RTM_MEM_WRITE), RTM_OK);
	t = rtm_thread_create(d, "returns", user_returns, &s_user, STACK_SIZE, HIGH_PRIO);
	CHECK(t != NULL);
	CHECK(s_seen.ended == NULL);
	CHECK_EQ(rtm_domain_delete(d), RTM_OK);
	osal_sleep_ms(1);
	CHECK(s_seen.ended == t);
	CHECK(s_seen.ended_domain == d);
out:
	rtm_thread_set_end_handler(NULL);
	rtm_syscall_set_handler(NULL);
}

#ifdef CONFIG_USERSPACE
/* Runs as an app thread: asks Zephyr for a kernel object directly, going around runtime */
static void user_alloc(void *arg)
{
	struct user_block *b = arg;

	b->obj = (uintptr_t)k_object_alloc(K_OBJ_SEM);
	b->done = 1;
}

void test_no_heap(void)
{
	void *obj;
	rtm_domain_t d;

	memset(&s_user, 0, sizeof(s_user));
	d = rtm_domain_create();
	CHECK(d != NULL);
	if (d == NULL)
		return;
	CHECK_EQ(rtm_domain_add(d, &s_user, sizeof(s_user), RTM_MEM_WRITE), RTM_OK);

	CHECK(rtm_thread_create(d, "alloc", user_alloc, &s_user, STACK_SIZE, HIGH_PRIO) != NULL);
	CHECK_EQ(s_user.done, 1);
	CHECK_EQ(s_user.obj, 0);
	/* The same call on a kernel thread gets one: the app thread was refused for its heap */
	obj = k_object_alloc(K_OBJ_SEM);
	CHECK(obj != NULL);
	k_object_free(obj);

	osal_sleep_ms(1);
	CHECK_EQ(rtm_domain_delete(d), RTM_OK);
}
#endif
