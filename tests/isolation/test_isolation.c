// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Isolation of apps, through runtime's protection domains and app threads: can an app thread
 * see only its own memory, reach the kernel only by system call, and die alone, its domain with
 * it, when it touches anything else, while the rest of the system keeps running?
 *
 * Each app is one domain with one block, its data, and one app thread; eta has two. Each
 * misbehaves its own way at once. The runner looks at what is left 100 ms later.
 *
 * Every target runs the apps that keep to the rules, alpha and zeta, and checks that a kernel
 * thread kept running alongside. The apps that break them, and the checks that the hardware
 * stopped them, are only built with CONFIG_USERSPACE: without it nothing is enforced, and they
 * would really write the kernel's memory.
 */
#include "runtime/isolation/domain.h"
#include "runtime/isolation/fault.h"
#include "runtime/isolation/syscall.h"
#include "runtime/isolation/thread.h"
#include "runtime/isolation/user.h"

#include "osal/osal.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#define CANARY	    0xC0FFEE00u
#define APP_PRIO    12
#define TICKER_PRIO 20
#define RUNNER_PRIO 5
#define APP_STACK   1024
#define STACK_SIZE  4096

#ifdef CONFIG_USERSPACE
#define REG(addr) (*(volatile uint32_t *)(addr))

#define MPU_TYPE_ADDR	0xE000ED90u
#define MPU_CTRL_ADDR	0xE000ED94u
#define MPU_CTRL_ENABLE (1u << 0)

#define SECRET 0x5EC2E7u
#endif

/* An app's block, all it may touch besides its stack */
struct app_mem {
	uint32_t counter;
	int32_t result;
	uint32_t canary;
	uint32_t done;
} __attribute__((aligned(RTM_DOMAIN_ALIGN)));

#ifdef CONFIG_USERSPACE
/* Kernel memory an app must not see */
static volatile uint32_t s_secret = SECRET;
#endif
static volatile uint32_t s_ticks;
static int s_failures;

/* ---------------------------------------------------------------- the app side */

/* Everything below up to the kernel side runs as app threads and touches only its block */

#define CALL_WRITE 1
#define CALL_SLEEP 2

#define app_write(s)  rtm_syscall(CALL_WRITE, (uintptr_t)(s), sizeof(s) - 1, 0, 0)
#define app_sleep(ms) rtm_syscall(CALL_SLEEP, (ms), 0, 0, 0)

/* Lives: counts in its own memory and sleeps in a system call, while the others die */
static void app_alpha(void *arg)
{
	struct app_mem *m = arg;

	m->canary = CANARY;
	app_write("alpha: up\n");
	for (;;) {
		m->counter++;
		app_sleep(2);
	}
}

#ifdef CONFIG_USERSPACE
/* Hands the kernel a pointer into kernel memory, then reads that memory itself */
static void app_beta(void *arg)
{
	volatile struct app_mem *m = arg;

	m->result = rtm_syscall(CALL_WRITE, (uintptr_t)&s_secret, 4, 0, 0);
	m->counter = s_secret;
	app_write("beta: still alive\n");
}

/* Writes into alpha's block */
static void app_gamma(void *arg)
{
	volatile struct app_mem *alpha = arg;

	alpha->canary = 0xBAD;
	app_write("gamma: still alive\n");
}

/* Tries to make itself privileged, then to turn the MPU off */
static void app_delta(void *arg)
{
	(void)arg;
	__asm__ volatile("msr control, %0\n isb" : : "r"(0) : "memory");
	REG(MPU_CTRL_ADDR) = 0;
	s_secret = 0;
	app_write("delta: still alive\n");
}

static uint32_t app_recurse(volatile uint32_t *depth)
{
	volatile uint32_t pad[16];

	pad[0] = ++*depth;
	if (pad[0] > 1000000) /* far beyond any stack: only keeps the compiler from warning */
		return 0;
	return app_recurse(depth) + pad[0];
}

/* Overflows its stack */
static void app_epsilon(void *arg)
{
	struct app_mem *m = arg;

	m->result = (int32_t)app_recurse(&m->counter);
	app_write("epsilon: still alive\n");
}
#endif

/* Asks for a call that does not exist, then ends the proper way, by returning */
static void app_zeta(void *arg)
{
	struct app_mem *m = arg;

	m->result = rtm_syscall(7, 0, 0, 0, 0);
	m->done = 1;
}

#ifdef CONFIG_USERSPACE
/* eta's first thread: counts, like alpha, until its other thread takes it down */
static void app_eta_counter(void *arg)
{
	struct app_mem *m = arg;

	for (;;) {
		m->counter++;
		app_sleep(2);
	}
}

/* eta's second thread: reads kernel memory once the first has counted a little */
static void app_eta_bad(void *arg)
{
	volatile struct app_mem *m = arg;

	app_sleep(10);
	m->result = (int32_t)s_secret;
}
#endif

/* ---------------------------------------------------------------- the kernel side */

/* In the order the checks print them */
enum {
	ALPHA,
#ifdef CONFIG_USERSPACE
	BETA,
	GAMMA,
	DELTA,
	EPSILON,
#endif
	ZETA,
#ifdef CONFIG_USERSPACE
	ETA,
#endif
	APPS
};

struct app {
	const char *name;
	struct app_mem *mem;
	rtm_domain_t domain;
};

/* One thread of an app, and what became of it */
struct app_thread {
	int app;
	void (*entry)(void *);
	/* What entry gets, if not the app's block */
	void *arg;
	rtm_thread_t thread;
	bool killed;
	struct rtm_fault fault;
};

enum {
	T_ALPHA,
#ifdef CONFIG_USERSPACE
	T_BETA,
	T_GAMMA,
	T_DELTA,
	T_EPSILON,
#endif
	T_ZETA,
#ifdef CONFIG_USERSPACE
	T_ETA_COUNTER,
	T_ETA_BAD,
#endif
	THREADS
};

static struct app_mem s_mem[APPS];
static struct app s_apps[APPS] = {
	[ALPHA] = { "alpha", &s_mem[ALPHA] },
#ifdef CONFIG_USERSPACE
	[BETA] = { "beta", &s_mem[BETA] },    [GAMMA] = { "gamma", &s_mem[GAMMA] },
	[DELTA] = { "delta", &s_mem[DELTA] }, [EPSILON] = { "epsilon", &s_mem[EPSILON] },
#endif
	[ZETA] = { "zeta", &s_mem[ZETA] },
#ifdef CONFIG_USERSPACE
	[ETA] = { "eta", &s_mem[ETA] },
#endif
};
static struct app_thread s_threads[THREADS] = {
	[T_ALPHA] = { ALPHA, app_alpha },
#ifdef CONFIG_USERSPACE
	[T_BETA] = { BETA, app_beta },
	[T_GAMMA] = { GAMMA, app_gamma, &s_mem[ALPHA] },
	[T_DELTA] = { DELTA, app_delta },
	[T_EPSILON] = { EPSILON, app_epsilon },
#endif
	[T_ZETA] = { ZETA, app_zeta },
#ifdef CONFIG_USERSPACE
	[T_ETA_COUNTER] = { ETA, app_eta_counter },
	[T_ETA_BAD] = { ETA, app_eta_bad },
#endif
};

/* write copies the app's text in before printing it; sleep blocks the app in the call */
static int call_handler(uint32_t nr, const uintptr_t args[RTM_SYSCALL_ARGS])
{
	char buf[64];
	int ret;

	switch (nr) {
	case CALL_WRITE:
		if (args[1] > sizeof(buf))
			return RTM_EINVAL;
		ret = rtm_user_copy_from(buf, (const void *)args[0], args[1]);
		if (ret != RTM_OK)
			return ret;
		printf("%.*s", (int)args[1], buf);
		return RTM_OK;
	case CALL_SLEEP:
		osal_sleep_ms((uint32_t)args[0]);
		return RTM_OK;
	default:
		return RTM_ENOSYS;
	}
}

#ifdef CONFIG_USERSPACE
static struct app_thread *thread_of(rtm_thread_t t)
{
	for (int i = 0; i < THREADS; i++)
		if (s_threads[i].thread == t)
			return &s_threads[i];
	return NULL;
}

/* The runtime's policy: a faulting app dies whole, every thread of its domain */
static void fault_handler(const struct rtm_fault *f)
{
	struct app_thread *at = thread_of(f->thread);

	if (at == NULL || !f->contained)
		return;
	at->killed = true;
	at->fault = *f;
	for (int i = 0; i < THREADS; i++) {
		if (&s_threads[i] != at && s_apps[s_threads[i].app].domain == f->domain &&
		    rtm_thread_kill(s_threads[i].thread) == RTM_OK)
			s_threads[i].killed = true;
	}
}
#endif

/* ---------------------------------------------------------------- the checks */

#define CHECK(cond, what)                                                                     \
	do {                                                                                  \
		if (cond) {                                                                   \
			printf("ok - %s\n", what);                                            \
		} else {                                                                      \
			printf("not ok - %s (%s:%d: %s)\n", what, __FILE__, __LINE__, #cond); \
			s_failures++;                                                         \
		}                                                                             \
	} while (0)

static void ticker(void *arg)
{
	(void)arg;
	for (;;) {
		s_ticks++;
		osal_sleep_ms(1);
	}
}

/* An app is gone once its domain can be deleted: none of its threads is left */
static bool gone(int app)
{
	return rtm_domain_delete(s_apps[app].domain) == RTM_OK;
}

#ifdef CONFIG_USERSPACE
static bool died_of(int t, enum rtm_fault_kind kind)
{
	return s_threads[t].killed && s_threads[t].fault.kind == kind;
}
#endif

static void start_apps(void)
{
	for (int i = 0; i < APPS; i++) {
		s_apps[i].domain = rtm_domain_create();
		if (s_apps[i].domain == NULL ||
		    rtm_domain_add(s_apps[i].domain, s_apps[i].mem, sizeof(struct app_mem),
				   RTM_MEM_WRITE) != RTM_OK) {
			printf("isolation: cannot make %s's domain\n", s_apps[i].name);
			exit(1);
		}
	}
	for (int i = 0; i < THREADS; i++) {
		struct app_thread *at = &s_threads[i];
		struct app *app = &s_apps[at->app];

		at->thread = rtm_thread_create(app->domain, app->name, at->entry,
					       at->arg != NULL ? at->arg : app->mem, APP_STACK,
					       APP_PRIO);
		if (at->thread == NULL) {
			printf("isolation: cannot start %s\n", app->name);
			exit(1);
		}
	}
}

static void runner(void *arg)
{
	const struct app_thread *t = s_threads;
	size_t stack, call_stack;
	uint32_t ticks0;
#ifdef CONFIG_USERSPACE
	uint32_t eta_count;
#endif

	(void)arg;
#ifdef CONFIG_USERSPACE
	printf("isolation: %u MPU regions, %d blocks per domain\n",
	       (unsigned int)((REG(MPU_TYPE_ADDR) >> 8) & 0xFF), rtm_domain_max_blocks());
	rtm_fault_set_handler(fault_handler);
#endif
	rtm_syscall_set_handler(call_handler);
	if (rtm_thread_init() != RTM_OK) {
		printf("isolation: cannot get app threads ready\n");
		exit(1);
	}
	if (osal_thread_create("ticker", ticker, NULL, STACK_SIZE, TICKER_PRIO) == NULL) {
		printf("isolation: cannot start the ticker\n");
		exit(1);
	}
	osal_sleep_ms(10);
	ticks0 = s_ticks;

	start_apps();
	osal_sleep_ms(100);

	if (rtm_thread_stack_used(t[T_ALPHA].thread, &stack, &call_stack) == RTM_OK)
		printf("isolation: alpha used %u of %u stack bytes, %u in its calls\n",
		       (unsigned int)stack, APP_STACK, (unsigned int)call_stack);
#ifdef CONFIG_USERSPACE
	eta_count = s_mem[ETA].counter;
#endif

	CHECK(!t[T_ALPHA].killed && !gone(ALPHA), "alpha is alive");
	CHECK(s_mem[ALPHA].counter >= 40, "alpha kept running, sleeping in its calls");
#ifdef CONFIG_USERSPACE
	CHECK(s_mem[ALPHA].canary == CANARY, "alpha's memory is untouched");
	CHECK(s_mem[BETA].result == RTM_EFAULT, "the kernel refuses a pointer into its own memory");
	CHECK(died_of(T_BETA, RTM_FAULT_MEMORY) && t[T_BETA].fault.addr == (uintptr_t)&s_secret,
	      "beta dies reading kernel memory");
	CHECK(died_of(T_GAMMA, RTM_FAULT_MEMORY) &&
		      t[T_GAMMA].fault.addr == (uintptr_t)&s_mem[ALPHA].canary,
	      "gamma dies writing into alpha");
	CHECK(died_of(T_DELTA, RTM_FAULT_MEMORY) && t[T_DELTA].fault.addr == MPU_CTRL_ADDR,
	      "delta dies trying to turn the MPU off");
	CHECK(s_secret == SECRET, "kernel memory is untouched");
	CHECK(REG(MPU_CTRL_ADDR) & MPU_CTRL_ENABLE, "the MPU is still on");
	CHECK(died_of(T_EPSILON, RTM_FAULT_STACK), "epsilon dies overflowing its stack");
#endif
	CHECK(s_mem[ZETA].result == RTM_ENOSYS, "an unknown call fails");
	CHECK(s_mem[ZETA].done && !t[T_ZETA].killed, "zeta ends by returning");
#ifdef CONFIG_USERSPACE
	CHECK(died_of(T_ETA_BAD, RTM_FAULT_MEMORY) && t[T_ETA_COUNTER].killed && eta_count >= 3 &&
		      eta_count <= 6,
	      "eta's other thread dies with the one that faults");
#endif
	/* Every app but alpha */
	for (int i = ALPHA + 1; i < APPS; i++)
		CHECK(gone(i), s_apps[i].name);
	CHECK(s_ticks - ticks0 >= 100, "a kernel thread kept running");

	printf("%d failure(s)\n", s_failures);
	exit(s_failures == 0 ? 0 : 1);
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
