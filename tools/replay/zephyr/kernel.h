/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * What the motion collector uses of Zephyr's kernel, for the host: see replay_tool.c.
 */
#ifndef REPLAY_ZEPHYR_KERNEL_H
#define REPLAY_ZEPHYR_KERNEL_H

#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define ARG_UNUSED(x) (void)(x)
#define MIN(a, b)     ((a) < (b) ? (a) : (b))
#define MAX(a, b)     ((a) > (b) ? (a) : (b))
#define ARRAY_SIZE(x) (sizeof(x) / sizeof((x)[0]))

typedef int64_t k_timeout_t;
#define K_FOREVER    INT64_C(-1)
#define K_NO_WAIT    INT64_C(0)
#define K_MSEC(ms)   ((k_timeout_t)(ms))
#define K_SECONDS(s) K_MSEC((s) * 1000)
/* A tick is a millisecond here */
#define k_ms_to_ticks_near32(ms) ((uint32_t)(ms))

struct k_sem {
	int unused;
};
#define K_SEM_DEFINE(name, initial, limit) struct k_sem name

void k_sem_give(struct k_sem *sem);
void k_sem_reset(struct k_sem *sem);
int k_sem_take(struct k_sem *sem, k_timeout_t timeout);
int32_t k_sleep(k_timeout_t timeout);

struct k_thread {
	int unused;
};
typedef char k_thread_stack_t;
typedef void (*k_thread_entry_t)(void *a, void *b, void *c);
#define K_THREAD_STACK_DEFINE(name, size) k_thread_stack_t name[1]
#define K_THREAD_STACK_SIZEOF(name)	  sizeof(name)

struct k_thread *k_thread_create(struct k_thread *thread, k_thread_stack_t *stack, size_t size,
				 k_thread_entry_t entry, void *a, void *b, void *c, int prio,
				 uint32_t options, k_timeout_t delay);
int k_thread_name_set(struct k_thread *thread, const char *name);
struct k_thread *k_current_get(void);
void k_thread_priority_set(struct k_thread *thread, int prio);

#endif
