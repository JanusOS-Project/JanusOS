/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * What the files of runtime's isolation share: the domain and thread structures, and the lock
 * over the state of app threads. Private to runtime/isolation.
 */
#ifndef RUNTIME_ISOLATION_INTERNAL_H
#define RUNTIME_ISOLATION_INTERNAL_H

#include "runtime/isolation/domain.h"
#include "runtime/isolation/thread.h"

#include "osal/osal.h"

#include <zephyr/kernel.h>

/* As many blocks as Zephyr's domains hold by default; the MPU usually allows fewer */
#define RTM_DOMAIN_BLOCKS 16

/* The system call number runtime keeps for itself: an app thread ending */
#define RTM_ZCALL_EXIT UINT32_MAX

struct rtm_domain_block {
	uintptr_t start;
	size_t size;
};

/*
 * The blocks are kept here as well as in Zephyr's domain, so that the checks, and the limit
 * where nothing is enforced, are the same with and without userspace.
 */
struct rtm_domain {
#ifdef CONFIG_USERSPACE
	struct k_mem_domain dom;
#endif
	struct rtm_domain_block blocks[RTM_DOMAIN_BLOCKS];
	int nblocks;
	/* Threads created in the domain that have not ended, under rtm_lock */
	int threads;
	/*
	 * Those that have not been reclaimed yet, under rtm_lock. A thread keeps its domain until
	 * the reaper has reclaimed it, so a domain deleted before then is only freed once they are:
	 * until then no new domain can take its address and be taken for it.
	 */
	int unreaped;
	bool deleted;
};

/*
 * An app thread. Not an osal thread: runtime makes and reclaims it itself. The state below the
 * stack changes under rtm_lock.
 */
struct rtm_thread {
	struct k_thread thread;
	k_thread_stack_t *stack;
	struct rtm_domain *domain;
	/* Runs on runtime's reaper once the thread has ended */
	osal_work_t reap;
	bool ended;
	/* rtm_thread_kill() was called; the thread ends when it is not in a system call */
	bool killed;
	/* System calls the thread is in: a handler may make calls of its own */
	uint8_t calls;
	/* rtm_thread_suspend() was called, and rtm_thread_resume() not since */
	bool suspend;
	/* Suspended with k_thread_suspend(), in its own code */
	bool suspended;
	/* Asked to suspend in a system call: waits on resume on the way out (syscall.c) */
	bool waiting;
	struct k_sem resume;
};

/*
 * Guards the count of each domain's threads and the state of app threads, which kills change
 * in interrupts too
 */
extern struct k_spinlock rtm_lock;

/* The app thread k is, if it is one */
struct rtm_thread *rtm_thread_of(struct k_thread *k);
/* The calling thread, if it is an app thread */
struct rtm_thread *rtm_thread_current(void);
/*
 * An app thread has ended, or is about to: it is reclaimed, and its domain may go. Callable in
 * interrupts and faults.
 */
void rtm_thread_ended(struct rtm_thread *t);
/* The calling app thread ends: it is reclaimed, and its domain may go */
FUNC_NORETURN void rtm_thread_exit(struct rtm_thread *t);

#endif /* RUNTIME_ISOLATION_INTERNAL_H */
