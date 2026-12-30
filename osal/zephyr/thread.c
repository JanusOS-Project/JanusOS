// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * OSAL backend for Zephyr: threads.
 */
#include "internal.h"
#include "osal/zephyr.h"

#include <zephyr/sys/slist.h>

struct osal_thread {
	struct k_thread thread;
	/* From the heap, as a kernel stack: osal's threads never run in user mode */
	k_thread_stack_t *stack;
	void (*entry)(void *arg);
	void *arg;
	/* Runs on the reaper thread once entry has returned */
	struct osal_work *reap;
	/* Created before osal_kernel_start(), still waiting to be started */
	sys_snode_t pending;
};

static bool s_started;
static sys_slist_t s_pending = SYS_SLIST_STATIC_INIT(&s_pending);

void osalz_threads_start(void)
{
	struct osal_thread *t;
	sys_snode_t *node;

	/*
	 * Every thread so far was made with a start delay of K_FOREVER. Started now in the order
	 * they were made, they run in that order among equal priorities.
	 */
	k_sched_lock();
	s_started = true;
	while ((node = sys_slist_get(&s_pending)) != NULL) {
		t = CONTAINER_OF(node, struct osal_thread, pending);
		k_thread_start(&t->thread);
	}
	k_sched_unlock();
}

static void thread_reap(void *arg)
{
	struct osal_thread *t = arg;

	/* Wait for the thread to be gone before its stack and object go */
	k_thread_join(&t->thread, K_FOREVER);
	osal_free(t->stack);
	osal_work_delete(t->reap);
	osal_free(t);
}

static void thread_main(void *p1, void *p2, void *p3)
{
	struct osal_thread *t = p1;

	ARG_UNUSED(p2);
	ARG_UNUSED(p3);
	t->entry(t->arg);
	osal_wdog_unwatch();
	osal_work_submit(t->reap);
}

osal_thread_t osalz_thread_create(const char *name, void (*entry)(void *), void *arg,
				  size_t stack_bytes, int zprio)
{
	struct osal_thread *t;
	bool started;

	t = osal_malloc(sizeof(*t));
	if (t == NULL)
		return NULL;
	t->stack = osal_malloc_aligned(Z_KERNEL_STACK_OBJ_ALIGN, K_KERNEL_STACK_LEN(stack_bytes));
	if (t->stack == NULL)
		goto err_free;
	t->reap = osal_work_create(osalz_reaper_q, thread_reap, t);
	if (t->reap == NULL)
		goto err_stack;
	t->entry = entry;
	t->arg = arg;

	k_sched_lock();
	started = s_started;
	k_thread_create(&t->thread, t->stack, stack_bytes, thread_main, t, NULL, NULL, zprio, 0,
			started ? K_NO_WAIT : K_FOREVER);
	k_thread_name_set(&t->thread, name != NULL ? name : "osal");
	if (!started)
		sys_slist_append(&s_pending, &t->pending);
	/* A new thread of higher priority runs here, before this call returns */
	k_sched_unlock();
	return t;

err_stack:
	osal_free(t->stack);
err_free:
	osal_free(t);
	return NULL;
}

osal_thread_t osal_thread_create(const char *name, void (*entry)(void *), void *arg,
				 size_t stack_bytes, osal_prio_t prio)
{
	if (entry == NULL || stack_bytes == 0 || prio >= OSAL_PRIO_COUNT)
		return NULL;
	return osalz_thread_create(name, entry, arg, stack_bytes, prio + PRIO_OFFSET);
}

int osal_zephyr_prio(osal_prio_t prio)
{
	return prio < OSAL_PRIO_COUNT ? prio + PRIO_OFFSET : OSAL_EINVAL;
}

struct foreach_ctx {
	void (*cb)(const char *name, bool is_current, void *user);
	void *user;
	k_tid_t self;
};

static void foreach_one(const struct k_thread *thread, void *user)
{
	struct foreach_ctx *ctx = user;
	const char *name = k_thread_name_get((k_tid_t)thread);

	ctx->cb(name != NULL ? name : "", thread == ctx->self, ctx->user);
}

void osal_thread_foreach(void (*cb)(const char *name, bool is_current, void *user), void *user)
{
	struct foreach_ctx ctx = { cb, user, k_current_get() };

	k_thread_foreach(foreach_one, &ctx);
}

#ifdef CONFIG_SCHED_THREAD_USAGE
struct usage_ctx {
	void (*cb)(const struct osal_thread_use *use, void *user);
	void *user;
};

static void usage_one(const struct k_thread *thread, void *user)
{
	struct usage_ctx *ctx = user;
	k_tid_t tid = (k_tid_t)thread;
	const char *name = k_thread_name_get(tid);
	k_thread_runtime_stats_t stats;
	struct osal_thread_use use = {
		.thread = thread,
		.name = name != NULL ? name : "",
		.idle = k_thread_priority_get(tid) == K_IDLE_PRIO,
	};

	if (k_thread_runtime_stats_get(tid, &stats) != 0)
		return;
	use.cycles = stats.execution_cycles;
	ctx->cb(&use, ctx->user);
}
#endif

void osal_thread_usage(void (*cb)(const struct osal_thread_use *use, void *user), void *user)
{
#ifdef CONFIG_SCHED_THREAD_USAGE
	struct usage_ctx ctx = { cb, user };

	k_thread_foreach(usage_one, &ctx);
#else
	ARG_UNUSED(cb);
	ARG_UNUSED(user);
#endif
}

struct waiting_ctx {
	const struct k_thread *thread;
	k_ticks_t left;
};

static void waiting_one(const struct k_thread *thread, void *user)
{
	struct waiting_ctx *ctx = user;
	/* 0 for a wait without a limit as well */
	k_ticks_t left = k_thread_timeout_remaining_ticks(thread);

	if (left > 0 && (ctx->thread == NULL || left < ctx->left))
		*ctx = (struct waiting_ctx){ thread, left };
}

const char *osal_thread_waiting(uint64_t *us)
{
	struct waiting_ctx ctx = { 0 };
	const char *name;

	k_thread_foreach(waiting_one, &ctx);
	if (ctx.thread == NULL)
		return NULL;
	*us = k_ticks_to_us_floor64(ctx.left);
	name = k_thread_name_get((k_tid_t)ctx.thread);
	return name != NULL ? name : "";
}

uint32_t osal_cpu_hz(void)
{
	return sys_clock_hw_cycles_per_sec();
}
