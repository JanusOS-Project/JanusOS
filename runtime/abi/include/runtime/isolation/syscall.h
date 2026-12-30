/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief The system call entry: how an app thread gets into the kernel.
 *
 * runtime only takes the caller into the kernel and back; numbering the calls and checking
 * their arguments is the handler's job.
 */
#ifndef RUNTIME_ISOLATION_SYSCALL_H
#define RUNTIME_ISOLATION_SYSCALL_H

#include "runtime/abi.h"

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Number of arguments of a system call, besides its number. */
#define RTM_SYSCALL_ARGS 4

/**
 * @brief Carries out system calls, see rtm_syscall_set_handler().
 *
 * Runs on the thread that made the call, privileged, so it may block like any kernel code.
 *
 * @param nr   The call's number, as the caller passed it.
 * @param args The call's arguments, as the caller passed them.
 * @return What rtm_syscall() returns.
 */
typedef int (*rtm_syscall_handler_t)(uint32_t nr, const uintptr_t args[RTM_SYSCALL_ARGS]);

/**
 * @brief Set the function that carries out system calls.
 *
 * @param handler The handler, or NULL to have every call fail with #RTM_ENOSYS.
 */
void rtm_syscall_set_handler(rtm_syscall_handler_t handler);

/**
 * @brief Make a system call.
 *
 * Runs the handler set with rtm_syscall_set_handler() on the calling thread, and returns what
 * it returned.
 *
 * @param nr The call's number.
 * @param a0 Its first argument.
 * @param a1 Its second.
 * @param a2 Its third.
 * @param a3 Its fourth.
 *
 * @return What the handler returned, or #RTM_ENOSYS if no handler is set.
 */
int rtm_syscall(uint32_t nr, uintptr_t a0, uintptr_t a1, uintptr_t a2, uintptr_t a3);

#ifdef __cplusplus
}
#endif

#endif /* RUNTIME_ISOLATION_SYSCALL_H */
