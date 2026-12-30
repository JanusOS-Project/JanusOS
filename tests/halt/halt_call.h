/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The halt test's own Zephyr system call, which faults in kernel mode.
 */
#ifndef TESTS_HALT_HALT_CALL_H
#define TESTS_HALT_HALT_CALL_H

#include <zephyr/toolchain.h>

/*
 * Runs an undefined instruction, privileged. A Zephyr system call, not one of runtime's: the
 * thread that makes it is not in a system call of runtime's when it faults.
 */
__syscall void halt_fault(void);

#include <zephyr/syscalls/halt_call.h>

#endif /* TESTS_HALT_HALT_CALL_H */
