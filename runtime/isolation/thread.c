// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * App threads. Each is a Zephyr thread runtime makes itself, K_USER with userspace, added to
 * its domain's memory domain before it first runs; osal does not know it. Once it has ended,
 * runtime's own reaper, a work queue above every priority apps run at, waits for it to be gone
 * and frees its stack and structure, as osal's reaper does for osal threads.
 */
#include "internal.h"
#include "rtm_zcall.h"

#include "osal/zephyr.h"

#include <zephyr/init.h>

#include <string.h>

#define REAPER_STACK 1024
/*
 * Apps run at osal priorities 26 to 31, so the reaper is always above them: an app that never
 * blocks must not starve it
 */
#define REAPER_PRIO 25
/* What CONFIG_INIT_STACKS fills stacks with, before any use */
#define STACK_FILL 0xAA

/*
 * An app thread's system calls run on its privileged stack. Zephyr does not fill that one, so
 * runtime does, to measure it; Cortex-M is the only architecture the layout is known for.
 */
#if defined(CONFIG_USERSPACE) && defined(CONFIG_CPU_CORTEX_M) && !defined(CONFIG_USE_SWITCH)
#define CALL_STACK_MEASURED 1
#else
#define CALL_STACK_MEASURED 0
#endif

/*
 * Killing and suspending an app thread rely on there being one CPU: under rtm_lock, with
 * interrupts off, nothing else runs, so the thread cannot get into or out of a system call
 * meanwhile. The
 * SF32LB52's second core, the LCPU, runs a program of its own (the Bluetooth controller) and only
 * talks to this one through shared memory and IPC; it is not SMP.
 */
BUILD_ASSERT(!IS_ENABLED(CONFIG_SMP), "runtime kills and suspends app threads assuming one CPU");

struct k_spinlock rtm_lock;

/* Zephyr's main thread, which never runs again once it has called osal_kernel_start() */
static k_tid_t s_main_thread;
/* Serializes rtm_thread_init() */
static K_MUTEX_DEFINE(s_init_mutex);
/* Made by rtm_thread_init(), and never deleted: app threads can be made once it is there */
static osal_workq_t s_reaper;
/* Told about each thread the reaper reclaims */
static void (*s_end_handler)(rtm_thread_t t);

/* Init levels from POST_KERNEL on run in the main thread, before main() */
static int note_main_thread(void)
{
	s_main_thread = k_current_get();
	return 0;
}
SYS_INIT(note_main_thread, APPLICATION, 0);

/*
 * An app thread starts here, in user mode where userspace is on, so it touches nothing of the
 * kernel's: entry and arg come in registers, and it leaves through a system call.
 */
static void restricted_main(void *entry, void *arg, void *p3)
{
	ARG_UNUSED(p3);
	((void (*)(void *))entry)(arg);
	rtm_zcall(RTM_ZCALL_EXIT, 0, 0, 0, 0);
	CODE_UNREACHABLE;
}

/*
 * An app thread's stack: from the kernel's heap, as a stack object a thread in user mode may
 * have, where there is user mode; else from the heap, as osal's threads' stacks are
 */
static k_thread_stack_t *stack_alloc(size_t bytes, int options)
{
#ifdef CONFIG_USERSPACE
	return k_thread_stack_alloc(bytes, options);
#else
	ARG_UNUSED(options);
	return osal_malloc_aligned(Z_KERNEL_STACK_OBJ_ALIGN, K_KERNEL_STACK_LEN(bytes));
#endif
}

static void stack_free(k_thread_stack_t *stack)
{
#ifdef CONFIG_USERSPACE
	k_thread_stack_free(stack);
#else
	osal_free(stack);
#endif
}
/*
 * Told by its entry point, which only the kernel can write; not by custom_data, which the
 * thread itself can set through a system call.
 */
struct rtm_thread *rtm_thread_of(struct k_thread *k)
{
	if (k == NULL || k->entry.pEntry != restricted_main)
		return NULL;
	return CONTAINER_OF(k, struct rtm_thread, thread);
}

struct rtm_thread *rtm_thread_current(void)
{
	return rtm_thread_of(k_current_get());
}

rtm_thread_t rtm_thread_self(void)
{
	return k_is_in_isr() ? NULL : rtm_thread_current();
}

rtm_domain_t rtm_thread_domain(rtm_thread_t t)
{
	return t->domain;
}

bool rtm_thread_alive(rtm_thread_t t)
{
	k_spinlock_key_t key = k_spin_lock(&rtm_lock);
	bool alive = !t->ended;

	k_spin_unlock(&rtm_lock, key);
	return alive;
}

void rtm_thread_set_end_handler(void (*handler)(rtm_thread_t t))
{
	s_end_handler = handler;
}

static void thread_reap(void *arg)
{
	struct rtm_thread *t = arg;
	void (*handler)(rtm_thread_t t) = s_end_handler;
	struct rtm_domain *d = t->domain;
	k_spinlock_key_t key;
	bool last;

	/* Wait for the thread to be gone before its stack and structure go */
	k_thread_join(&t->thread, K_FOREVER);
	if (handler != NULL)
		handler(t);
	key = k_spin_lock(&rtm_lock);
	last = --d->unreaped == 0 && d->deleted;
	k_spin_unlock(&rtm_lock, key);
	if (last)
		osal_free(d);
	stack_free(t->stack);
	osal_work_delete(t->reap);
	osal_free(t);
}

void rtm_thread_ended(struct rtm_thread *t)
{
	k_spinlock_key_t key = k_spin_lock(&rtm_lock);
	bool first = !t->ended;

	if (first) {
		t->ended = true;
		t->domain->threads--;
	}
	k_spin_unlock(&rtm_lock, key);
	if (first)
		osal_work_submit(t->reap);
}

FUNC_NORETURN void rtm_thread_exit(struct rtm_thread *t)
{
	rtm_thread_ended(t);
	k_thread_abort(k_current_get());
	CODE_UNREACHABLE;
}

int rtm_thread_kill(rtm_thread_t t)
{
	struct rtm_thread *self = k_is_in_isr() ? NULL : rtm_thread_current();
	k_spinlock_key_t key;
	bool now;

	/* An app thread's own code cannot kill; its handlers, and interrupts, can */
	if (t == NULL || (self != NULL && self->calls == 0))
		return RTM_EINVAL;

	key = k_spin_lock(&rtm_lock);
	t->killed = true;
	now = !t->ended && t->calls == 0;
	if (now) {
		t->ended = true;
		t->domain->threads--;
		/*
		 * Outside a system call it holds nothing of the kernel's. Aborted under the lock,
		 * so it cannot get into a call first.
		 */
		k_thread_abort(&t->thread);
	}
	k_spin_unlock(&rtm_lock, key);
	if (now)
		osal_work_submit(t->reap);
	return RTM_OK;
}

/* Only kernel threads suspend and resume app threads */
static bool may_suspend(rtm_thread_t t)
{
	return t != NULL && !k_is_in_isr() && rtm_thread_current() == NULL;
}

int rtm_thread_suspend(rtm_thread_t t)
{
	k_spinlock_key_t key;

	if (!may_suspend(t))
		return RTM_EINVAL;
	key = k_spin_lock(&rtm_lock);
	if (!t->ended && !t->suspend) {
		t->suspend = true;
		/*
		 * In its own code it holds nothing of the kernel's, and stops where it is. In a
		 * system call its handler may hold a lock others wait for, of the data center, the
		 * storage or the kernel heap, so it stops on the way out instead (syscall.c). A
		 * call that waits for an event could stop where it waits; there is none yet.
		 */
		if (t->calls == 0) {
			t->suspended = true;
			k_thread_suspend(&t->thread);
		}
	}
	k_spin_unlock(&rtm_lock, key);
	return RTM_OK;
}

int rtm_thread_resume(rtm_thread_t t)
{
	k_spinlock_key_t key;

	if (!may_suspend(t))
		return RTM_EINVAL;
	key = k_spin_lock(&rtm_lock);
	if (t->suspend) {
		t->suspend = false;
		if (t->suspended) {
			t->suspended = false;
			k_thread_resume(&t->thread);
		} else if (t->waiting) {
			t->waiting = false;
			k_sem_give(&t->resume);
		}
		/* Otherwise it is still in its call, and goes on as if never asked */
	}
	k_spin_unlock(&rtm_lock, key);
	return RTM_OK;
}

/*
 * The one place that tells whether the kernel has been started: Zephyr's main thread runs
 * before osal_kernel_start() and never after it.
 */
int rtm_thread_init(void)
{
	int ret = RTM_OK;

	if (k_is_in_isr() || rtm_thread_current() != NULL || s_main_thread == NULL ||
	    k_current_get() == s_main_thread)
		return RTM_EINVAL;
	k_mutex_lock(&s_init_mutex, K_FOREVER);
	if (s_reaper == NULL)
		s_reaper = osal_workq_create("rtm_reaper", REAPER_STACK, REAPER_PRIO);
	if (s_reaper == NULL)
		ret = RTM_ENOMEM;
	k_mutex_unlock(&s_init_mutex);
	return ret;
}

rtm_thread_t rtm_thread_create(rtm_domain_t d, const char *name, void (*entry)(void *), void *arg,
			       size_t stack_bytes, osal_prio_t prio)
{
	/* A user thread's stack is a kernel object, with room for its system calls */
	int options = IS_ENABLED(CONFIG_USERSPACE) ? K_USER : 0;
	int zprio = osal_zephyr_prio(prio);
	struct rtm_thread *t;
	k_spinlock_key_t key;

	if (d == NULL || entry == NULL || stack_bytes == 0 || zprio < 0 || k_is_in_isr() ||
	    rtm_thread_current() != NULL || s_reaper == NULL)
		return NULL;

	t = osal_malloc(sizeof(*t));
	if (t == NULL)
		return NULL;
	t->stack = stack_alloc(stack_bytes, options);
	if (t->stack == NULL)
		goto err_free;
	t->reap = osal_work_create(s_reaper, thread_reap, t);
	if (t->reap == NULL)
		goto err_stack;
	t->domain = d;
	t->ended = false;
	t->killed = false;
	t->calls = 0;
	t->suspend = false;
	t->suspended = false;
	t->waiting = false;
	k_sem_init(&t->resume, 0, 1);
	key = k_spin_lock(&rtm_lock);
	d->threads++;
	d->unreaped++;
	k_spin_unlock(&rtm_lock, key);

	k_thread_create(&t->thread, t->stack, stack_bytes, restricted_main, entry, arg, NULL, zprio,
			options, K_FOREVER);
#if CALL_STACK_MEASURED
	/* All of it but the frame its first switch loads, at the top */
	memset((void *)t->thread.arch.priv_stack_start, STACK_FILL,
	       t->thread.callee_saved.psp - t->thread.arch.priv_stack_start);
#endif
	/*
	 * A new thread takes on its creator's heap, in the end the system heap the main thread
	 * starts with, and Zephyr's calls that allocate for a thread, k_object_alloc() among them,
	 * draw on it. An app thread gets none, so that going around runtime to the kernel cannot
	 * get it memory. Set before it first runs, and without userspace too, alike.
	 */
	k_thread_heap_assign(&t->thread, NULL);
#ifdef CONFIG_USERSPACE
	/* Into its domain before it first runs */
	k_mem_domain_add_thread(&d->dom, &t->thread);
#endif
	k_thread_name_set(&t->thread, name != NULL ? name : "rtm");
	/*
	 * Apps take turns on a slice of their own, while the other threads keep Zephyr's. Set
	 * before it first runs: Zephyr then stops the caller's own slice until it next switches.
	 */
	k_thread_time_slice_set(&t->thread, k_ms_to_ticks_ceil32(CONFIG_JANUS_APP_TIMESLICE_MS),
				NULL, NULL);
	k_thread_start(&t->thread);
	return t;

err_stack:
	stack_free(t->stack);
err_free:
	osal_free(t);
	return NULL;
}

/* The most of t's privileged stack used, where its system calls run on one */
static size_t call_stack_used(struct rtm_thread *t)
{
#if CALL_STACK_MEASURED
	const uint8_t *p = (const uint8_t *)t->thread.arch.priv_stack_start;
	const uint8_t *end = (const uint8_t *)t->thread.arch.priv_stack_end;

	/* It grows down, from the end */
	while (p < end && *p == STACK_FILL)
		p++;
	return end - p;
#else
	ARG_UNUSED(t);
	return 0;
#endif
}

int rtm_thread_stack_used(rtm_thread_t t, size_t *stack, size_t *call_stack)
{
	size_t unused;

	if (t == NULL || stack == NULL || call_stack == NULL)
		return RTM_EINVAL;
	if (k_thread_stack_space_get(&t->thread, &unused) != 0)
		return RTM_ERROR;
	*stack = t->thread.stack_info.size - unused;
	*call_stack = call_stack_used(t);
	return RTM_OK;
}
