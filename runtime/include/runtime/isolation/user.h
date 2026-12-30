/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief App memory, as seen from a system call handler.
 *
 * A handler reads what an argument points to and writes results back only through these, so
 * that an app cannot have the kernel touch memory the app itself may not.
 */
#ifndef RUNTIME_ISOLATION_USER_H
#define RUNTIME_ISOLATION_USER_H

#include "runtime/abi.h"

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Copy memory from the thread that made a system call.
 *
 * For system call handlers, to read what an argument points to. On an app thread, where
 * domains are enforced, nothing is copied unless the thread itself may read all of @p n bytes
 * at @p src; on any other thread this only copies. Copy before checking what the memory holds:
 * another thread of the domain could change it meanwhile.
 *
 * @param dst Kernel memory to copy to.
 * @param src The calling thread's memory.
 * @param n   Bytes to copy.
 * @retval RTM_OK     The memory is copied.
 * @retval RTM_EFAULT The thread may not read the memory; nothing is copied.
 */
int rtm_user_copy_from(void *dst, const void *src, size_t n);

/**
 * @brief Copy memory to the thread that made a system call.
 *
 * For system call handlers, to write a result where an argument points. On an app thread,
 * where domains are enforced, nothing is copied unless the thread itself may write all of
 * @p n bytes at @p dst; on any other thread this only copies.
 *
 * @param dst The calling thread's memory.
 * @param src Kernel memory to copy from.
 * @param n   Bytes to copy.
 * @retval RTM_OK     The memory is copied.
 * @retval RTM_EFAULT The thread may not write the memory; nothing is copied.
 */
int rtm_user_copy_to(void *dst, const void *src, size_t n);

/**
 * @brief Copy a string from the thread that made a system call.
 *
 * As rtm_user_copy_from(), for a string that ends in a NUL: the thread must be able to read it
 * and its NUL, and nothing beyond is read.
 *
 * @param dst  Kernel memory to copy to; it gets the string and its NUL.
 * @param src  The calling thread's string.
 * @param size Bytes at @p dst: the longest string taken is one shorter.
 * @retval RTM_OK     The string is copied.
 * @retval RTM_EINVAL It has no NUL within @p size bytes; nothing is copied.
 * @retval RTM_EFAULT The thread may not read it; nothing is copied.
 */
int rtm_user_copy_str(char *dst, const char *src, size_t size);

#ifdef __cplusplus
}
#endif

#endif /* RUNTIME_ISOLATION_USER_H */
