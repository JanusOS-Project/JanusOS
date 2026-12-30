/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The one Zephyr system call runtime defines: rtm_syscall() goes through it, and it hands the
 * call to the handler set with rtm_syscall_set_handler(). Private to runtime.
 */
#ifndef RUNTIME_ISOLATION_RTM_ZCALL_H
#define RUNTIME_ISOLATION_RTM_ZCALL_H

#include <stdint.h>
#include <zephyr/toolchain.h>

__syscall int rtm_zcall(uint32_t nr, uintptr_t a0, uintptr_t a1, uintptr_t a2, uintptr_t a3);

#include <zephyr/syscalls/rtm_zcall.h>

#endif /* RUNTIME_ISOLATION_RTM_ZCALL_H */
