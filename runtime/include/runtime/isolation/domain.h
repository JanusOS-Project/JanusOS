/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief Protection domains: the memory a group of app threads may touch.
 *
 * Besides their own stacks and the program's code and constants, the threads of a domain may
 * touch only its blocks, each readable, and writable or executable as asked. One app is one
 * domain.
 */
#ifndef RUNTIME_ISOLATION_DOMAIN_H
#define RUNTIME_ISOLATION_DOMAIN_H

#include "runtime/abi.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Protection domain handle. */
typedef struct rtm_domain *rtm_domain_t;

/** Blocks of a protection domain start and end on multiples of this many bytes. */
#define RTM_DOMAIN_ALIGN 32u
/** rtm_domain_add() flag: the threads may write the block, not only read it. */
#define RTM_MEM_WRITE (1u << 0)
/** rtm_domain_add() flag: the threads may run code in the block. */
#define RTM_MEM_EXEC (1u << 1)

/**
 * @brief Tell whether protection domains are enforced.
 *
 * Where they are, the hardware stops an app thread that touches memory outside its domain.
 * Where they are not (a simulator without an MPU), every call behaves the same, but nothing
 * stops it.
 *
 * @return true if domains are enforced.
 */
bool rtm_domain_enforced(void);

/**
 * @brief Get how many blocks one protection domain can hold.
 *
 * Each block takes an MPU region, and the kernel keeps some regions for itself.
 *
 * @return The number of blocks, at least 1.
 */
int rtm_domain_max_blocks(void);

/**
 * @brief Create a protection domain, without any blocks.
 *
 * Not callable from interrupts.
 *
 * @return The domain handle, or NULL if memory runs out.
 */
rtm_domain_t rtm_domain_create(void);

/**
 * @brief Let the threads of a protection domain touch a block of memory.
 *
 * Every block can be read. The memory stays the caller's: the domain only refers to it. The
 * same memory may be in several domains, which then share it. Not callable from interrupts.
 *
 * @param d     The domain.
 * @param start Start of the block, a multiple of #RTM_DOMAIN_ALIGN.
 * @param size  Size of the block in bytes, a multiple of #RTM_DOMAIN_ALIGN, not 0.
 * @param flags 0 for read only, or one of #RTM_MEM_WRITE and #RTM_MEM_EXEC: a block is never
 *              both writable and executable.
 * @retval RTM_OK     The block is in the domain.
 * @retval RTM_ENOMEM The domain already holds rtm_domain_max_blocks() blocks.
 * @retval RTM_EINVAL @p d is NULL, @p start or @p size is not a multiple of
 *                    #RTM_DOMAIN_ALIGN, @p size is 0 or runs past the end of memory,
 *                    @p flags is not allowed, the block overlaps one already in @p d, or
 *                    the call was made from an interrupt.
 */
int rtm_domain_add(rtm_domain_t d, void *start, size_t size, uint32_t flags);

/**
 * @brief Delete a protection domain.
 *
 * The memory of its blocks stays the caller's. Not callable from interrupts.
 *
 * @param d The domain.
 * @retval RTM_OK     The domain is deleted.
 * @retval RTM_EINVAL @p d is NULL, a thread created in it has not ended, or the call was made
 *                    from an interrupt.
 */
int rtm_domain_delete(rtm_domain_t d);

#ifdef __cplusplus
}
#endif

#endif /* RUNTIME_ISOLATION_DOMAIN_H */
