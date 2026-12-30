// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Runtime tests: apps, from creation to deletion, suspended and resumed, and the calls every
 * app has.
 *
 * Each app has one block, its app_mem, and leaves there what it saw. Apps run below the runner,
 * so the runner looks at them whenever it blocks. The groups that need a system call to block
 * in use call_handler(), and give the runtime its handlers back with rtm_init() after.
 */
#include "harness.h"

#include "runtime/app.h"
#include "runtime/isolation/domain.h"
#include "runtime/isolation/syscall.h"

#include "osal/zephyr.h"

#include <zephyr/kernel.h>

#include <string.h>

/* An app's block, all it may touch besides its stack */
struct app_mem {
	int32_t r[4];
	uint32_t count;
	uint32_t done;
	uint32_t after;
} __attribute__((aligned(RTM_DOMAIN_ALIGN)));

static struct app_mem s_mem[3];

/* The only calls of manage_handler() and slow_handler(), out of call_handler()'s range */
#define CALL_MANAGE 100
#define CALL_SLOW   101

static rtm_app_t make_app(const char *name, void (*entry)(void *), struct app_mem *m)
{
	struct rtm_block b = { m, sizeof(*m), RTM_MEM_WRITE };
	struct rtm_app_config cfg = {
		.name = name,
		.blocks = &b,
		.nblocks = 1,
		.entry = entry,
		.arg = m,
	};

	memset(m, 0, sizeof(*m));
	return rtm_app_create(&cfg);
}

/* ---------------------------------------------------------------- the apps */

/* Returns at once */
static void app_hello(void *arg)
{
	struct app_mem *m = arg;

	m->done = 1;
}

/* Counts once a millisecond, forever */
static void app_loop(void *arg)
{
	struct app_mem *m = arg;

	for (;;) {
		m->count++;
		osal_sleep_ms(1);
	}
}

/* Sleeps 20 ms inside a system call, then returns */
static void app_in_call(void *arg)
{
	struct app_mem *m = arg;

	m->count = 1;
	rtm_syscall(CALL_SLEEP, 20, 0, 0, 0);
	m->after = 1;
}

static int app_log(const char *s)
{
	return rtm_syscall(RTM_CALL_LOG, (uintptr_t)s, strlen(s), 0, 0);
}

/* Asks for the version and logs a line */
static void app_calls(void *arg)
{
	struct app_mem *m = arg;

	m->r[0] = rtm_syscall(RTM_CALL_VERSION, 0, 0, 0, 0);
	m->r[1] = app_log("hello");
	m->done = 1;
}

/* Exits with 42 */
static void app_exit(void *arg)
{
	struct app_mem *m = arg;

	rtm_syscall(RTM_CALL_EXIT, 42, 0, 0, 0);
	m->after = 1;
}

/* Kernel memory: an app may not hand it to the kernel */
static char s_kernel_text[16] = "kernel text";

/* app_bad_calls() tries every call number after RTM_CALL_WAIT and below this one */
#define CALLS_TRIED 128

/*
 * Makes calls that fail. No number after RTM_CALL_WAIT is a call: apps have runtime/abi.h's
 * calls and no other, and none of those reads a topic, so system state such as system/device
 * stays out of their reach. count is how many of those numbers did not answer RTM_ENOSYS.
 */
static void app_bad_calls(void *arg)
{
	struct app_mem *m = arg;

	m->r[0] = rtm_syscall(99, 0, 0, 0, 0);
	m->r[1] = rtm_syscall(RTM_CALL_LOG, (uintptr_t)"x", RTM_LOG_MAX + 1, 0, 0);
	m->r[2] = rtm_syscall(RTM_CALL_LOG, (uintptr_t)s_kernel_text, 11, 0, 0);
	for (uint32_t nr = RTM_CALL_WAIT + 1; nr < CALLS_TRIED; nr++) {
		if (rtm_syscall(nr, 0, 0, 0, 0) != RTM_ENOSYS)
			m->count++;
	}
	m->done = 1;
}

/* Sleeps 20 ms in a system call, then counts once a millisecond */
static void app_call_then_loop(void *arg)
{
	struct app_mem *m = arg;

	m->r[0] = rtm_syscall(CALL_SLOW, 20, 0, 0, 0);
	m->after = 1;
	for (;;) {
		m->count++;
		osal_sleep_ms(1);
	}
}

/* Has its system call handler try what only kernel threads may do */
static void app_manage(void *arg)
{
	struct app_mem *m = arg;

	m->r[0] = rtm_syscall(CALL_MANAGE, 0, 0, 0, 0);
	m->done = 1;
}

/* ---------------------------------------------------------------- the checks */

void test_app_config(void)
{
	struct rtm_block bad = { &s_mem[0], sizeof(s_mem[0]) + 4, RTM_MEM_WRITE };
	struct rtm_block many[17];
	struct rtm_app_config cfg = {
		.name = "bad",
		.entry = app_hello,
	};
	struct rtm_app_config c;
	rtm_app_t app;

	/* The first group to make apps: none until rtm_init() */
	CHECK_EQ(rtm_init_before_start, RTM_EINVAL);
	CHECK(rtm_app_create(&cfg) == NULL);
	CHECK_EQ(rtm_init(), RTM_OK);
	CHECK(rtm_app_create(NULL) == NULL);
	c = cfg;
	c.name = NULL;
	CHECK(rtm_app_create(&c) == NULL);
	c = cfg;
	c.entry = NULL;
	CHECK(rtm_app_create(&c) == NULL);
	c = cfg;
	c.blocks = &bad;
	c.nblocks = 1;
	CHECK(rtm_app_create(&c) == NULL);
	c = cfg;
	c.blocks = many;
	c.nblocks = rtm_domain_max_blocks() + 1;
	CHECK(rtm_app_create(&c) == NULL);

	/* No blocks is fine; a name too long is cut; never started, it can go at once */
	c = cfg;
	c.name = "a name much too long for an app";
	app = rtm_app_create(&c);
	CHECK(app != NULL);
	if (app == NULL)
		return;
	CHECK_EQ(rtm_app_state(app), RTM_APP_CREATED);
	CHECK_EQ(rtm_app_end_reason(app), RTM_END_NONE);
	CHECK(!rtm_app_alive(app));
	CHECK_EQ(rtm_app_kill(app), RTM_EINVAL);
	CHECK_EQ(rtm_app_wait(app, OSAL_NO_WAIT), RTM_ETIMEOUT);
	CHECK(!rtm_app_alive(app));
	CHECK_EQ(rtm_app_delete(app), RTM_OK);
	CHECK_EQ(rtm_app_delete(NULL), RTM_EINVAL);
	CHECK_EQ(rtm_app_start(NULL), RTM_EINVAL);
	CHECK_EQ(rtm_app_kill(NULL), RTM_EINVAL);
	CHECK_EQ(rtm_app_wait(NULL, OSAL_NO_WAIT), RTM_EINVAL);
}

struct thread_seen {
	int prio;
	size_t stack;
	bool found;
};

static void find_app_thread(const struct k_thread *thread, void *user)
{
	struct thread_seen *seen = user;
	const char *name = k_thread_name_get((k_tid_t)thread);

	if (name != NULL && strcmp(name, "hello") == 0) {
		seen->prio = k_thread_priority_get((k_tid_t)thread);
		seen->stack = thread->stack_info.size;
		seen->found = true;
	}
}

void test_app_return(void)
{
	struct thread_seen seen = { 0 };
	struct app_mem *m = &s_mem[0];
	rtm_app_t app;

	rtm_init();
	app = make_app("hello", app_hello, m);
	CHECK(app != NULL);
	if (app == NULL)
		return;
	CHECK_EQ(rtm_app_start(app), RTM_OK);
	CHECK_EQ(rtm_app_state(app), RTM_APP_RUNNING);
	CHECK(rtm_app_alive(app));
	CHECK_EQ(rtm_app_start(app), RTM_EINVAL);
	CHECK_EQ(rtm_app_delete(app), RTM_EINVAL);
	CHECK_EQ(m->done, 0);

	/*
	 * It runs at the priority and with the stack every app gets. The test sets
	 * CONFIG_JANUS_APP_PRIO to 26, not the default, so that a runtime ignoring it shows.
	 */
	k_thread_foreach(find_app_thread, &seen);
	CHECK(seen.found);
	CHECK_EQ(CONFIG_JANUS_APP_PRIO, 26);
	CHECK_EQ(seen.prio, osal_zephyr_prio(CONFIG_JANUS_APP_PRIO));
	CHECK(seen.stack >= CONFIG_JANUS_APP_STACK_SIZE);

	/* Its thread returns, and the app ends */
	CHECK_EQ(rtm_app_wait(app, OSAL_WAIT_FOREVER), RTM_OK);
	CHECK_EQ(m->done, 1);
	CHECK_EQ(rtm_app_state(app), RTM_APP_ENDED);
	CHECK_EQ(rtm_app_end_reason(app), RTM_END_RETURNED);
	CHECK_EQ(rtm_app_exit_code(app), 0);
	CHECK_EQ(rtm_app_wait(app, OSAL_NO_WAIT), RTM_OK);
	/* Killing it now changes nothing: it ended first by returning */
	CHECK_EQ(rtm_app_kill(app), RTM_OK);
	CHECK_EQ(rtm_app_end_reason(app), RTM_END_RETURNED);
	CHECK(!rtm_app_alive(app));
	CHECK_EQ(rtm_app_delete(app), RTM_OK);
}

void test_app_kill(void)
{
	struct app_mem *m = &s_mem[0];
	uint32_t t0, count;
	rtm_app_t app;

	rtm_init();
	app = make_app("loop", app_loop, m);
	CHECK(app != NULL);
	if (app == NULL)
		return;
	CHECK_EQ(rtm_app_start(app), RTM_OK);
	t0 = test_next_tick();
	CHECK_EQ(rtm_app_wait(app, 10), RTM_ETIMEOUT);
	CHECK_EQ(osal_time_ms() - t0, 10);
	CHECK(m->count >= 9);

	CHECK_EQ(rtm_app_kill(app), RTM_OK);
	count = m->count;
	/* Its thread has ended; the app ends once the thread is reclaimed */
	CHECK_EQ(rtm_app_state(app), RTM_APP_ENDING);
	CHECK_EQ(rtm_app_end_reason(app), RTM_END_KILLED);
	CHECK_EQ(rtm_app_delete(app), RTM_EINVAL);
	CHECK_EQ(rtm_app_wait(app, OSAL_WAIT_FOREVER), RTM_OK);
	CHECK_EQ(m->count, count);
	CHECK_EQ(rtm_app_end_reason(app), RTM_END_KILLED);
	CHECK_EQ(rtm_app_exit_code(app), 0);
	CHECK(!rtm_app_alive(app));
	CHECK_EQ(rtm_app_delete(app), RTM_OK);
}

void test_app_kill_in_call(void)
{
	struct app_mem *m = &s_mem[0];
	rtm_app_t app;
	uint32_t t0;

	rtm_init();
	rtm_syscall_set_handler(call_handler);
	app = make_app("in call", app_in_call, m);
	CHECK(app != NULL);
	if (app == NULL)
		goto out;
	t0 = test_next_tick();
	CHECK_EQ(rtm_app_start(app), RTM_OK);
	osal_sleep_ms(5);
	CHECK_EQ(m->count, 1);

	/* It is ending at once, but its thread only ends as the call returns */
	CHECK_EQ(rtm_app_kill(app), RTM_OK);
	CHECK_EQ(rtm_app_state(app), RTM_APP_ENDING);
	CHECK_EQ(rtm_app_wait(app, OSAL_WAIT_FOREVER), RTM_OK);
	CHECK_EQ(osal_time_ms() - t0, 20);
	CHECK_EQ(m->after, 0);
	/* Its thread then ended by leaving the call, but the app was killed first */
	CHECK_EQ(rtm_app_end_reason(app), RTM_END_KILLED);
	CHECK(!rtm_app_alive(app));
	CHECK_EQ(rtm_app_delete(app), RTM_OK);
out:
	rtm_init();
}

void test_app_calls(void)
{
	struct app_mem *m = &s_mem[0];
	rtm_app_t app;

	rtm_init();
	/* Only apps make the runtime's calls */
	CHECK_EQ(rtm_syscall(RTM_CALL_VERSION, 0, 0, 0, 0), RTM_ENOSYS);

	/* It prints "calls: hello" */
	app = make_app("calls", app_calls, m);
	CHECK(app != NULL);
	if (app == NULL)
		return;
	CHECK_EQ(rtm_app_start(app), RTM_OK);
	CHECK_EQ(rtm_app_wait(app, OSAL_WAIT_FOREVER), RTM_OK);
	CHECK_EQ(m->done, 1);
	CHECK_EQ(m->r[0], RTM_ABI_VERSION);
	CHECK_EQ(m->r[1], RTM_OK);
	CHECK_EQ(rtm_app_end_reason(app), RTM_END_RETURNED);
	CHECK(!rtm_app_alive(app));
	CHECK_EQ(rtm_app_delete(app), RTM_OK);

	app = make_app("exit", app_exit, m);
	CHECK(app != NULL);
	if (app == NULL)
		return;
	CHECK_EQ(rtm_app_start(app), RTM_OK);
	CHECK_EQ(rtm_app_wait(app, OSAL_WAIT_FOREVER), RTM_OK);
	CHECK_EQ(m->after, 0);
	CHECK_EQ(rtm_app_end_reason(app), RTM_END_EXITED);
	CHECK_EQ(rtm_app_exit_code(app), 42);
	/* Killing it now changes nothing: it exited first */
	CHECK_EQ(rtm_app_kill(app), RTM_OK);
	CHECK_EQ(rtm_app_end_reason(app), RTM_END_EXITED);
	CHECK(!rtm_app_alive(app));
	CHECK_EQ(rtm_app_delete(app), RTM_OK);

	app = make_app("bad calls", app_bad_calls, m);
	CHECK(app != NULL);
	if (app == NULL)
		return;
	CHECK_EQ(rtm_app_start(app), RTM_OK);
	CHECK_EQ(rtm_app_wait(app, OSAL_WAIT_FOREVER), RTM_OK);
	CHECK_EQ(m->done, 1);
	CHECK_EQ(m->r[0], RTM_ENOSYS);
	/* A call added to the ABI shows here, to be reviewed for what it lets apps read */
	CHECK_EQ(m->count, 0);
	CHECK_EQ(m->r[1], RTM_EINVAL);
	/* Where nothing is enforced the kernel's memory is the app's as well, and is printed */
	CHECK_EQ(m->r[2], rtm_domain_enforced() ? RTM_EFAULT : RTM_OK);
	CHECK(!rtm_app_alive(app));
	CHECK_EQ(rtm_app_delete(app), RTM_OK);
}

/* What only kernel threads may do, tried by app_manage()'s handler on s_victim */
static rtm_app_t s_victim;

static int manage_handler(uint32_t nr, const uintptr_t args[RTM_SYSCALL_ARGS])
{
	struct rtm_app_config cfg = { .name = "x", .entry = app_hello };
	int refused = 0;

	(void)args;
	if (nr != CALL_MANAGE)
		return RTM_ENOSYS;
	refused += rtm_app_create(&cfg) == NULL;
	refused += rtm_app_start(s_victim) == RTM_EINVAL;
	refused += rtm_app_kill(s_victim) == RTM_EINVAL;
	refused += rtm_app_wait(s_victim, OSAL_NO_WAIT) == RTM_EINVAL;
	refused += rtm_app_delete(s_victim) == RTM_EINVAL;
	refused += rtm_app_suspend(s_victim) == RTM_EINVAL;
	refused += rtm_app_resume(s_victim) == RTM_EINVAL;
	return refused;
}

/* In a timer's interrupt: only killing is allowed */
static struct isr_seen {
	int start;
	int suspend;
	int kill;
	bool create_refused;
} s_isr;

static void isr_manage(struct k_timer *timer)
{
	struct rtm_app_config cfg = { .name = "x", .entry = app_hello };

	(void)timer;
	s_isr.create_refused = rtm_app_create(&cfg) == NULL;
	s_isr.start = rtm_app_start(s_victim);
	s_isr.suspend = rtm_app_suspend(s_victim);
	s_isr.kill = rtm_app_kill(s_victim);
}

static K_TIMER_DEFINE(s_isr_timer, isr_manage, NULL);

void test_app_callers(void)
{
	struct app_mem *m = &s_mem[0], *v = &s_mem[1];
	rtm_app_t app;

	rtm_init();
	rtm_syscall_set_handler(manage_handler);
	s_victim = make_app("victim", app_loop, v);
	app = make_app("manage", app_manage, m);
	CHECK(s_victim != NULL && app != NULL);
	if (s_victim == NULL || app == NULL)
		goto out;
	CHECK_EQ(rtm_app_start(s_victim), RTM_OK);

	/* From an app's system call handler, all seven are refused */
	CHECK_EQ(rtm_app_start(app), RTM_OK);
	CHECK_EQ(rtm_app_wait(app, OSAL_WAIT_FOREVER), RTM_OK);
	CHECK_EQ(m->done, 1);
	CHECK_EQ(m->r[0], 7);
	CHECK_EQ(rtm_app_state(s_victim), RTM_APP_RUNNING);
	CHECK(!rtm_app_alive(app));
	CHECK_EQ(rtm_app_delete(app), RTM_OK);

	/* From an interrupt, killing works and nothing else does */
	k_timer_start(&s_isr_timer, K_MSEC(1), K_NO_WAIT);
	osal_sleep_ms(5);
	CHECK(s_isr.create_refused);
	CHECK_EQ(s_isr.start, RTM_EINVAL);
	CHECK_EQ(s_isr.suspend, RTM_EINVAL);
	CHECK_EQ(s_isr.kill, RTM_OK);
	CHECK_EQ(rtm_app_wait(s_victim, OSAL_WAIT_FOREVER), RTM_OK);
	CHECK_EQ(rtm_app_end_reason(s_victim), RTM_END_KILLED);
	CHECK_EQ(rtm_app_delete(s_victim), RTM_OK);
out:
	rtm_init();
}

/* Set once slow_handler() has slept as long as asked, as its call is about to return */
static uint32_t s_call_done;

static int slow_handler(uint32_t nr, const uintptr_t args[RTM_SYSCALL_ARGS])
{
	if (nr != CALL_SLOW)
		return RTM_ENOSYS;
	osal_sleep_ms((uint32_t)args[0]);
	s_call_done = 1;
	return RTM_OK;
}

void test_app_suspend(void)
{
	struct app_mem *m = &s_mem[0];
	uint32_t count;
	rtm_app_t app;

	rtm_init();
	app = make_app("loop", app_loop, m);
	CHECK(app != NULL);
	if (app == NULL)
		return;
	CHECK_EQ(rtm_app_suspend(app), RTM_EINVAL);
	CHECK_EQ(rtm_app_resume(app), RTM_EINVAL);
	CHECK_EQ(rtm_app_start(app), RTM_OK);
	osal_sleep_ms(10);
	CHECK(m->count >= 9);

	/* In its own code it stops at once, and goes on once resumed */
	CHECK_EQ(rtm_app_suspend(app), RTM_OK);
	CHECK_EQ(rtm_app_state(app), RTM_APP_SUSPENDED);
	count = m->count;
	osal_sleep_ms(10);
	CHECK_EQ(m->count, count);
	CHECK_EQ(rtm_app_suspend(app), RTM_OK);
	CHECK_EQ(rtm_app_resume(app), RTM_OK);
	CHECK_EQ(rtm_app_state(app), RTM_APP_RUNNING);
	CHECK(rtm_app_alive(app));
	osal_sleep_ms(10);
	CHECK(m->count >= count + 9);
	CHECK_EQ(rtm_app_resume(app), RTM_OK);
	CHECK_EQ(rtm_app_state(app), RTM_APP_RUNNING);
	CHECK(rtm_app_alive(app));

	/* Suspended, it can still be killed */
	CHECK_EQ(rtm_app_suspend(app), RTM_OK);
	CHECK_EQ(rtm_app_kill(app), RTM_OK);
	CHECK_EQ(rtm_app_wait(app, OSAL_WAIT_FOREVER), RTM_OK);
	CHECK_EQ(rtm_app_end_reason(app), RTM_END_KILLED);
	CHECK_EQ(rtm_app_suspend(app), RTM_OK);
	CHECK_EQ(rtm_app_resume(app), RTM_OK);
	CHECK_EQ(rtm_app_state(app), RTM_APP_ENDED);
	CHECK(!rtm_app_alive(app));
	CHECK_EQ(rtm_app_delete(app), RTM_OK);
}

void test_app_suspend_in_call(void)
{
	struct app_mem *m = &s_mem[0];
	rtm_app_t app;

	rtm_init();
	rtm_syscall_set_handler(slow_handler);

	/* Suspended in its 20 ms call: the call finishes, then the app stops before its own code */
	s_call_done = 0;
	app = make_app("in call", app_call_then_loop, m);
	CHECK(app != NULL);
	if (app == NULL)
		goto out;
	CHECK_EQ(rtm_app_start(app), RTM_OK);
	osal_sleep_ms(5);
	CHECK_EQ(rtm_app_suspend(app), RTM_OK);
	CHECK_EQ(rtm_app_state(app), RTM_APP_SUSPENDED);
	osal_sleep_ms(25);
	CHECK_EQ(s_call_done, 1);
	CHECK_EQ(m->after, 0);
	CHECK_EQ(rtm_app_resume(app), RTM_OK);
	osal_sleep_ms(5);
	CHECK_EQ(m->r[0], RTM_OK);
	CHECK_EQ(m->after, 1);
	CHECK(m->count >= 4);
	CHECK_EQ(rtm_app_kill(app), RTM_OK);
	CHECK_EQ(rtm_app_wait(app, OSAL_WAIT_FOREVER), RTM_OK);
	CHECK(!rtm_app_alive(app));
	CHECK_EQ(rtm_app_delete(app), RTM_OK);

	/* Resumed before its call returned: it never stops */
	s_call_done = 0;
	app = make_app("in call", app_call_then_loop, m);
	CHECK(app != NULL);
	if (app == NULL)
		goto out;
	CHECK_EQ(rtm_app_start(app), RTM_OK);
	osal_sleep_ms(5);
	CHECK_EQ(rtm_app_suspend(app), RTM_OK);
	CHECK_EQ(rtm_app_resume(app), RTM_OK);
	osal_sleep_ms(20);
	CHECK_EQ(s_call_done, 1);
	CHECK_EQ(m->after, 1);
	CHECK_EQ(rtm_app_kill(app), RTM_OK);
	CHECK_EQ(rtm_app_wait(app, OSAL_WAIT_FOREVER), RTM_OK);
	CHECK(!rtm_app_alive(app));
	CHECK_EQ(rtm_app_delete(app), RTM_OK);
out:
	rtm_init();
}

#ifdef CONFIG_USERSPACE
/* Kernel memory an app may not touch */
static volatile uint32_t s_kernel_word = 0x12345678;

/* Writes kernel memory */
static void app_fault(void *arg)
{
	volatile struct app_mem *m = arg;

	m->count = 1;
	s_kernel_word = 0;
	m->after = 1;
}

void test_app_fault(void)
{
	struct app_mem *m = &s_mem[0], *other = &s_mem[1];
	rtm_app_t app, bystander;

	rtm_init();
	app = make_app("fault", app_fault, m);
	bystander = make_app("bystander", app_loop, other);
	CHECK(app != NULL && bystander != NULL);
	if (app == NULL || bystander == NULL)
		return;
	CHECK_EQ(rtm_app_start(bystander), RTM_OK);
	CHECK_EQ(rtm_app_start(app), RTM_OK);
	CHECK_EQ(rtm_app_wait(app, OSAL_WAIT_FOREVER), RTM_OK);
	CHECK_EQ(m->count, 1);
	CHECK_EQ(m->after, 0);
	CHECK_EQ(s_kernel_word, 0x12345678);
	CHECK_EQ(rtm_app_end_reason(app), RTM_END_FAULT);
	CHECK_EQ(rtm_app_exit_code(app), 0);
	CHECK(!rtm_app_alive(app));
	CHECK_EQ(rtm_app_delete(app), RTM_OK);

	/* The other app went on */
	CHECK_EQ(rtm_app_state(bystander), RTM_APP_RUNNING);
	osal_sleep_ms(5);
	CHECK(other->count >= 5);
	CHECK_EQ(rtm_app_kill(bystander), RTM_OK);
	CHECK_EQ(rtm_app_wait(bystander, OSAL_WAIT_FOREVER), RTM_OK);
	CHECK_EQ(rtm_app_delete(bystander), RTM_OK);
}
#endif
