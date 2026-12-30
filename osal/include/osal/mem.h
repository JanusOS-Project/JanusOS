/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief OSAL: the heap.
 *
 * One heap for everything of the program's: osal_malloc()'s blocks, threads' stacks, queues'
 * buffers, the C library's malloc() and LVGL's pool. It has all the RAM the program's static
 * data leaves, found as it starts (osal_heap_region()), not a size set at build time. The
 * kernel's own allocations have a heap of their own (osal_kernel_heap_stats()).
 */
#ifndef OSAL_MEM_H
#define OSAL_MEM_H

#include "osal/common.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Allocate memory from the heap.
 *
 * Not callable from interrupts.
 *
 * @param size Size in bytes.
 * @return The memory, or NULL if the heap cannot satisfy the request.
 */
void *osal_malloc(size_t size);

/**
 * @brief Allocate memory from the heap at an address a multiple of align, a power of 2.
 *
 * @param align The alignment, a power of 2.
 * @param size  Bytes.
 *
 * @return The memory, or NULL. Freed with osal_free().
 */
void *osal_malloc_aligned(size_t align, size_t size);

/**
 * @brief Allocate a pool the program cannot start without, as LVGL's: never NULL; a heap
 * without room for it stops the program, saying so, at once rather than later.
 *
 * @param size Bytes.
 *
 * @return The memory.
 */
void *osal_pool_alloc(size_t size);

/**
 * @brief Free memory allocated by osal_malloc().
 *
 * @param p The memory. NULL is ignored.
 */
void osal_free(void *p);

/**
 * @brief Get how much of the heap is in use.
 *
 * Counts what osal_malloc() gave out and has not been freed: among it the object and stack of
 * every osal thread, until the thread has ended and been reclaimed. The allocator's own
 * overhead is included, so the value is only good to compare with another one: after the same
 * allocations and frees it is the same.
 *
 * Not callable from interrupts.
 *
 * @return Bytes in use.
 */
size_t osal_heap_used(void);

/** What a heap holds, in bytes: all of it, what is given out now, and the most ever at once */
struct osal_heap_stats {
	size_t size;
	size_t used;
	size_t max_used;
};

/**
 * @brief The heap's, osal_malloc()'s.
 *
 * @param st Where they go.
 *
 * @return #OSAL_OK.
 */
int osal_heap_stats(struct osal_heap_stats *st);

/**
 * @brief The kernel's own heap's: #OSAL_OK, or #OSAL_EINVAL if there is none.
 *
 * @param st Where they go.
 *
 * @return #OSAL_OK, or #OSAL_EINVAL.
 */
int osal_kernel_heap_stats(struct osal_heap_stats *st);

/**
 * @brief Say how the memory is used, a line at a time to line(): the heap, the kernel's heap,
 * and each thread's stack, its size and, where the kernel fills stacks to tell
 * (CONFIG_INIT_STACKS), the most of it ever used. For a development command, "mem".
 *
 * @param line Called with each line.
 * @param user line()'s own.
 */
void osal_mem_report(void (*line)(const char *text, void *user), void *user);

/**
 * @brief For a port: the RAM the heap has, from start, size bytes. By default what follows the
 * static data to the end of the RAM.
 *
 * @param start Set to where the heap starts.
 * @param size  Set to its bytes.
 */
void osal_heap_region(uintptr_t *start, size_t *size);

#ifdef __cplusplus
}
#endif

#endif /* OSAL_MEM_H */
