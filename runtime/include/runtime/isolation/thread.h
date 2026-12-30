/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief App threads: threads in a protection domain, behind the MPU.
 */
#ifndef RUNTIME_ISOLATION_THREAD_H
#define RUNTIME_ISOLATION_THREAD_H

#include "runtime/abi.h"
#include "runtime/isolation/domain.h"

#include "osal/osal.h"

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/** App thread handle. */
typedef struct rtm_thread *rtm_thread_t;

/**
 * @brief Get app threads ready to be made.
 *
 * Makes the reaper that reclaims app threads once they have ended. Until it has succeeded,
 * rtm_thread_create() fails. Calling it again once it has succeeded does nothing.
 *
 * Callable from kernel threads once osal_kernel_start() has been called, not from interrupts
 * nor from app threads: not from main() before osal_kernel_start(), nor from an init function.
 *
 * @retval RTM_OK     App threads can be made.
 * @retval RTM_EINVAL The call was made before osal_kernel_start() or where it is not allowed.
 * @retval RTM_ENOMEM Memory ran out.
 */
int rtm_thread_init(void);

/**
 * @brief Create an app thread in a protection domain and make it ready to run.
 *
 * Where domains are enforced the thread runs unprivileged and touches only its own stack, its
 * domain's blocks, and the program's code and constants; touching anything else is a fault,
 * which ends it (see rtm_fault_set_handler()). Its only way into the kernel is rtm_syscall(), and
 * of the osal calls it may make only osal_sleep_ms() and osal_time_ms(). It has no kernel heap
 * to draw on: a Zephyr call that would allocate for it fails. It ends when @p entry returns, and
 * is then reclaimed; the handle is not valid any more after that. One that runs
 * CONFIG_JANUS_APP_TIMESLICE_MS without blocking gives way to the next ready thread of its
 * priority.
 *
 * Callable from kernel threads once rtm_thread_init() has succeeded, not from interrupts nor
 * from app threads.
 *
 * @param d           The domain.
 * @param name        Name for debugging; may be NULL.
 * @param entry       Thread function.
 * @param arg         Passed to @p entry.
 * @param stack_bytes Stack size in bytes.
 * @param prio        Priority, as for osal_thread_create().
 * @return The thread handle, or NULL on invalid arguments, on a call made before
 *         rtm_thread_init() or where it is not allowed, or if memory runs out.
 */
rtm_thread_t rtm_thread_create(rtm_domain_t d, const char *name, void (*entry)(void *), void *arg,
			       size_t stack_bytes, osal_prio_t prio);

/**
 * @brief End an app thread.
 *
 * A thread running its own code ends at once. One inside a system call ends as the call
 * returns, so that a handler never stops halfway, holding a lock; a handler that blocks delays
 * the end. Either way the thread is then reclaimed, as if its entry had returned. Killing a
 * thread that has already ended, or been killed, does nothing.
 *
 * Callable from kernel threads, interrupts and system call handlers, an app thread's own
 * included, but not from an app thread's own code. @p t must not have been reclaimed yet.
 *
 * @param t The thread.
 * @retval RTM_OK     The thread has ended, or will as its system call returns.
 * @retval RTM_EINVAL @p t is NULL, or the call was made from an app thread outside a system
 *                    call handler.
 */
int rtm_thread_kill(rtm_thread_t t);

/**
 * @brief Suspend an app thread: it gets no CPU until resumed.
 *
 * A thread running its own code stops at once. One inside a system call stops as the call
 * returns, before it gets back to its own code, so that a handler never stops halfway, holding
 * a lock; a handler that blocks delays the stop. A suspended thread can be killed, and ends at
 * once. Suspending a thread that is suspended, or has ended, does nothing.
 *
 * Callable from kernel threads only. @p t must not have been reclaimed yet.
 *
 * @param t The thread.
 * @retval RTM_OK     The thread is suspended, or will be as its system call returns.
 * @retval RTM_EINVAL @p t is NULL, or the call was made from an interrupt or an app thread.
 */
int rtm_thread_suspend(rtm_thread_t t);

/**
 * @brief Resume an app thread that was suspended.
 *
 * It goes on where it stopped. One asked to suspend inside a system call, and resumed before
 * the call returned, does not stop at all. Resuming a thread that is not suspended does nothing.
 *
 * Callable from kernel threads only. @p t must not have been reclaimed yet.
 *
 * @param t The thread.
 * @retval RTM_OK     The thread runs again.
 * @retval RTM_EINVAL @p t is NULL, or the call was made from an interrupt or an app thread.
 */
int rtm_thread_resume(rtm_thread_t t);

/**
 * @brief Get the most stack an app thread has used so far.
 *
 * For debugging and tests, and for sizing stacks. Counted from how much of the stack has been
 * written. @p t must not have been reclaimed yet.
 *
 * @param t          The thread.
 * @param stack      Receives the bytes of its stack used.
 * @param call_stack Receives the bytes used of the separate stack its system calls run on,
 *                   where domains are enforced; 0 otherwise, as the calls then run on the
 *                   thread's stack.
 * @retval RTM_OK     Both are filled in.
 * @retval RTM_EINVAL @p t, @p stack or @p call_stack is NULL.
 * @retval RTM_ERROR  The kernel cannot tell.
 */
int rtm_thread_stack_used(rtm_thread_t t, size_t *stack, size_t *call_stack);

/**
 * @brief Get the calling thread, if it is an app thread.
 *
 * For system call handlers, which run on the calling app thread. Not callable from an app
 * thread's own code.
 *
 * @return The calling app thread, or NULL in a kernel thread or an interrupt.
 */
rtm_thread_t rtm_thread_self(void);

/**
 * @brief Get the domain an app thread was created in.
 *
 * Callable anywhere, interrupts included. @p t must not have been reclaimed yet.
 *
 * @param t The thread, not NULL.
 * @return Its domain.
 */
rtm_domain_t rtm_thread_domain(rtm_thread_t t);

/**
 * @brief Tell whether an app thread has not ended yet.
 *
 * It ends when its entry returns, when it is killed (once its system call returns, if it is in
 * one) and when it faults. Callable anywhere, interrupts included. @p t must not have been
 * reclaimed yet.
 *
 * @param t The thread, not NULL.
 * @return true until it has ended.
 */
bool rtm_thread_alive(rtm_thread_t t);

/**
 * @brief Set the function told about every app thread that is reclaimed.
 *
 * Once an app thread has ended and is gone, runtime's reaper calls @p handler with it, just
 * before freeing what the thread had, in the order the threads ended. While @p handler runs the
 * thread may still be passed to rtm_thread_domain() and rtm_thread_stack_used(); after it
 * returns the handle is not valid any more. The domain may have been deleted meanwhile, but no
 * domain created since has its address. @p handler runs on the reaper thread and may block,
 * which delays the reclaiming of the threads after it.
 *
 * @param handler The function, or NULL for none.
 */
void rtm_thread_set_end_handler(void (*handler)(rtm_thread_t t));

#ifdef __cplusplus
}
#endif

#endif /* RUNTIME_ISOLATION_THREAD_H */
