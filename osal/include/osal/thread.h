/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief OSAL: threads.
 */
#ifndef OSAL_THREAD_H
#define OSAL_THREAD_H

#include "osal/common.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Create a thread and make it ready to run.
 *
 * If the new thread has a higher priority than the caller, it runs before this call returns.
 * The thread ends when @p entry returns, and its resources are then reclaimed.
 *
 * @param name        Thread name for debugging, may be truncated. NULL gives a default name.
 * @param entry       Thread entry point.
 * @param arg         Argument passed to @p entry.
 * @param stack_bytes Stack size in bytes.
 * @param prio        Priority, below #OSAL_PRIO_COUNT.
 * @return The thread handle, or NULL if @p entry is NULL, @p stack_bytes is 0, @p prio is out
 *         of range or memory runs out.
 */
osal_thread_t osal_thread_create(const char *name, void (*entry)(void *), void *arg,
				 size_t stack_bytes, osal_prio_t prio);

/**
 * @brief Call a function for every thread in the system.
 *
 * For debugging and tests only. @p cb must not block, nor create or end threads.
 *
 * @param cb   Called once per thread with its name and whether it is the calling thread.
 * @param user Passed to @p cb.
 */
void osal_thread_foreach(void (*cb)(const char *name, bool is_current, void *user), void *user);

/** What a thread has used of the CPU, for osal_thread_usage(). */
struct osal_thread_use {
	/** Tells the threads apart, until one ends and another takes its place. */
	const void *thread;
	/** Its name, empty if it has none. */
	const char *name;
	/** CPU cycles since it was created, with those of the interrupts that came meanwhile. */
	uint64_t cycles;
	/** It is the one that runs when no other can. */
	bool idle;
};

/**
 * @brief Tell for every thread in the system how much of the CPU it has used.
 *
 * Interrupts stay off for as long as it takes. In a build without the kernel's accounting of
 * threads (CONFIG_SCHED_THREAD_USAGE) @p cb is never called.
 *
 * @param cb   Called once per thread; what it is given is valid only during the call. It must
 *             not block, nor create or end threads.
 * @param user Passed to @p cb.
 */
void osal_thread_usage(void (*cb)(const struct osal_thread_use *use, void *user), void *user);

/**
 * @brief Name the thread whose wait with a time limit ends first.
 *
 * Interrupts stay off for as long as it takes. They may be off already.
 *
 * @param us Set to the microseconds left of that wait, if there is one.
 * @return The thread's name, empty if it has none and valid while it lives; NULL if no thread
 *         waits with a limit. A timer or delayed work item that is no osal one is not a thread's.
 */
const char *osal_thread_waiting(uint64_t *us);

/**
 * @brief Get the CPU's clock rate as the system starts.
 *
 * @return Cycles per second. A governor may change the rate later without a change here.
 */
uint32_t osal_cpu_hz(void);

#ifdef __cplusplus
}
#endif

#endif /* OSAL_THREAD_H */
