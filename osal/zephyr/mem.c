// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * OSAL backend for Zephyr: the heap. Everything of Janus's is allocated from it, osal_malloc()'s
 * blocks, threads' stacks, queues' buffers, the C library's malloc() and LVGL's pool: all the
 * RAM the program's static data leaves, as osal_heap_region() gives it, rather than pools of
 * sizes set at build time. Zephyr's own heap, k_malloc()'s, is left to the kernel's own
 * allocations, small (CONFIG_HEAP_MEM_POOL_SIZE).
 */
#include "internal.h"

#include <zephyr/linker/linker-defs.h>
#include <zephyr/logging/log.h>
#include <zephyr/logging/log_ctrl.h>
#include <zephyr/sys/sys_heap.h>

#include <errno.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

LOG_MODULE_REGISTER(heap, CONFIG_JANUS_HEAP_LOG_LEVEL);

static struct sys_heap s_heap;
static struct k_spinlock s_lock;
static bool s_ready;

#if defined(CONFIG_COMMON_LIBC_MALLOC)
/* Zephyr's malloc() given all the RAM left would be given the heap's: one or the other */
BUILD_ASSERT(CONFIG_COMMON_LIBC_MALLOC_ARENA_SIZE >= 0,
	     "the C library's malloc() over the RAM osal's heap has: COMMON_LIBC_MALLOC=n");
#endif

/*
 * The RAM the heap has: after the static data, to the end of the program's RAM as its linker
 * script has it, which on the watch stops short of the code in the same PSRAM
 * (boards/hk/hk10promax/psram.ld).
 */
__weak void osal_heap_region(uintptr_t *start, size_t *size)
{
	uintptr_t end = (uintptr_t)__kernel_ram_end;

	*start = ROUND_UP((uintptr_t)_end, 8);
	*size = end > *start ? end - *start : 0;
}

/* The heap, set up on its first use, which may come before the kernel runs, and said */
static struct sys_heap *heap(void)
{
	k_spinlock_key_t key;
	uintptr_t start;
	size_t size;
	bool first = false;

	if (s_ready)
		return &s_heap;
	key = k_spin_lock(&s_lock);
	if (!s_ready) {
		osal_heap_region(&start, &size);
		sys_heap_init(&s_heap, (void *)start, size);
		s_ready = true;
		first = true;
	}
	k_spin_unlock(&s_lock, key);
	if (first)
		LOG_INF("%zu bytes, 0x%08lx to 0x%08lx", size, (unsigned long)start,
			(unsigned long)(start + size));
	return &s_heap;
}

void *osal_malloc_aligned(size_t align, size_t size)
{
	struct sys_heap *h = heap();
	k_spinlock_key_t key = k_spin_lock(&s_lock);
	void *p = align ? sys_heap_aligned_alloc(h, align, size) : sys_heap_alloc(h, size);

	k_spin_unlock(&s_lock, key);
	return p;
}

void *osal_malloc(size_t size)
{
	return osal_malloc_aligned(0, size);
}

void osal_free(void *p)
{
	k_spinlock_key_t key;

	if (p == NULL)
		return;
	key = k_spin_lock(&s_lock);
	sys_heap_free(&s_heap, p);
	k_spin_unlock(&s_lock, key);
}

void *osal_pool_alloc(size_t size)
{
	void *p = osal_malloc(size);
	struct osal_heap_stats st;

	if (p == NULL) {
		(void)osal_heap_stats(&st);
		LOG_ERR("a pool of %zu bytes does not fit, %zu of %zu bytes free", size,
			st.size - st.used, st.size);
		LOG_PANIC();
		k_panic();
	}
	return p;
}

/* What a sys_heap holds, as osal_heap_stats() has it */
static int stats_of(struct sys_heap *h, struct osal_heap_stats *st)
{
	struct sys_memory_stats s;
	int rc = sys_heap_runtime_stats_get(h, &s);

	if (rc != 0)
		return OSAL_EINVAL;
	st->size = s.allocated_bytes + s.free_bytes;
	st->used = s.allocated_bytes;
	st->max_used = s.max_allocated_bytes;
	return OSAL_OK;
}

int osal_heap_stats(struct osal_heap_stats *st)
{
	struct sys_heap *h = heap();
	k_spinlock_key_t key = k_spin_lock(&s_lock);
	int rc = stats_of(h, st);

	k_spin_unlock(&s_lock, key);
	return rc;
}

size_t osal_heap_used(void)
{
	struct osal_heap_stats st;

	return osal_heap_stats(&st) == OSAL_OK ? st.used : 0;
}

/*
 * The heap behind k_malloc(). Zephyr does not tell which of its heaps that is, so it is the
 * static heap that holds a block k_malloc() gives out. Found on the first call; a race finds the
 * same heap twice.
 */
static struct k_heap *kernel_heap(void)
{
	static struct k_heap *s_kheap;
	struct k_heap *heaps;
	uint8_t *p;
	int n;

	if (s_kheap != NULL)
		return s_kheap;
	p = k_malloc(1);
	if (p == NULL)
		return NULL;
	n = k_heap_array_get(&heaps);
	for (int i = 0; i < n; i++) {
		uint8_t *start = heaps[i].heap.init_mem;

		if (p >= start && p < start + heaps[i].heap.init_bytes)
			s_kheap = &heaps[i];
	}
	k_free(p);
	return s_kheap;
}

int osal_kernel_heap_stats(struct osal_heap_stats *st)
{
	struct k_heap *h = kernel_heap();
	k_spinlock_key_t key;
	int rc;

	if (h == NULL)
		return OSAL_EINVAL;
	key = k_spin_lock(&h->lock);
	rc = stats_of(&h->heap, st);
	k_spin_unlock(&h->lock, key);
	return rc;
}

/* One line of osal_mem_report() */
static void say(void (*line)(const char *, void *), void *user, const char *fmt, ...)
{
	char text[96];
	va_list ap;

	va_start(ap, fmt);
	vsnprintk(text, sizeof(text), fmt, ap);
	va_end(ap);
	line(text, user);
}

struct report {
	void (*line)(const char *, void *);
	void *user;
};

static void report_thread(const struct k_thread *thread, void *arg)
{
	const struct report *r = arg;
	const char *name = k_thread_name_get((k_tid_t)thread);
	size_t size = thread->stack_info.size;

#ifdef CONFIG_INIT_STACKS
	/* How much was used, from the stack filled as it was made: the runtime's builds */
	size_t unused;

	if (k_thread_stack_space_get(thread, &unused) == 0) {
		say(r->line, r->user, "stack %s: %zu of %zu bytes used at most",
		    name && name[0] ? name : "?", size - unused, size);
		return;
	}
#endif
	say(r->line, r->user, "stack %s: %zu bytes", name && name[0] ? name : "?", size);
}

void osal_mem_report(void (*line)(const char *text, void *user), void *user)
{
	struct report r = { line, user };
	struct osal_heap_stats st;
	uintptr_t start;
	size_t size;

	osal_heap_region(&start, &size);
	if (osal_heap_stats(&st) == OSAL_OK)
		say(line, user, "heap at 0x%08lx: %zu of %zu bytes used, %zu at most",
		    (unsigned long)start, st.used, st.size, st.max_used);
	if (osal_kernel_heap_stats(&st) == OSAL_OK)
		say(line, user, "kernel heap: %zu of %zu bytes used, %zu at most", st.used, st.size,
		    st.max_used);
	/* Printing with the threads' list unlocked: the line may block */
	k_thread_foreach_unlocked(report_thread, &r);
}

#if !defined(CONFIG_COMMON_LIBC_MALLOC)
/*
 * With COMMON_LIBC_MALLOC off, littlefs and RF calibration share this
 * heap. The page parser supplies its own budgeted allocation functions.
 */
void *malloc(size_t size)
{
	void *p = osal_malloc(size);

	if (p == NULL && size != 0)
		errno = ENOMEM;
	return p;
}

void free(void *p)
{
	osal_free(p);
}

void *calloc(size_t n, size_t size)
{
	size_t bytes;
	void *p;

	if (size != 0 && n > SIZE_MAX / size) {
		errno = ENOMEM;
		return NULL;
	}
	bytes = n * size;
	p = malloc(bytes);
	if (p != NULL)
		memset(p, 0, bytes);
	return p;
}

/*
 * A new block and the old one's bytes copied into it, outside the lock: sys_heap_realloc()
 * copies under it, the interrupts off for as long
 */
void *realloc(void *p, size_t size)
{
	k_spinlock_key_t key;
	size_t old;
	void *q;

	if (p == NULL)
		return malloc(size);
	if (size == 0) {
		free(p);
		return NULL;
	}
	key = k_spin_lock(&s_lock);
	old = sys_heap_usable_size(&s_heap, p);
	k_spin_unlock(&s_lock, key);
	if (old >= size)
		return p;
	q = malloc(size);
	if (q == NULL)
		return NULL;
	memcpy(q, p, old);
	free(p);
	return q;
}

void *aligned_alloc(size_t align, size_t size)
{
	void *p;

	/* sys_heap asserts on any other */
	if (align == 0 || (align & (align - 1)) != 0) {
		errno = EINVAL;
		return NULL;
	}
	p = osal_malloc_aligned(align, size);
	if (p == NULL && size != 0)
		errno = ENOMEM;
	return p;
}
#endif
