// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * OSAL contract tests: threads and their priorities.
 */
#include "harness.h"
#include "osal/zephyr.h"

#include <string.h>

static void set_flag(void *arg)
{
	*(bool *)arg = true;
}

static void just_return(void *arg)
{
	(void)arg;
}

static void count_thread(const char *name, bool is_current, void *user)
{
	(void)name;
	(void)is_current;
	(*(int *)user)++;
}

struct uses {
	unsigned threads, idle;
	uint64_t runner;
};

static void add_use(const struct osal_thread_use *use, void *user)
{
	struct uses *uses = user;

	uses->threads++;
	uses->idle += use->idle;
	if (strcmp(use->name, "runner") == 0)
		uses->runner = use->cycles;
}

/* The cycles a thread runs for are counted as its own, where the kernel counts them */
static void test_thread_usage(void)
{
	struct uses before = { 0 }, after = { 0 };
	uint32_t start = osal_time_ms();
	uint64_t ran;

	CHECK(osal_cpu_hz() > 0);
	osal_thread_usage(add_use, &before);
	while (osal_time_ms() - start < 10)
		;
	osal_sleep_ms(20);
	osal_thread_usage(add_use, &after);
#ifdef CONFIG_SCHED_THREAD_USAGE
	CHECK(before.threads > 1);
	CHECK_EQ(after.idle, 1);
	/* 9 to 10 ms of a loop, and none of the sleep */
	ran = (after.runner - before.runner) * 1000 / osal_cpu_hz();
	CHECK(ran >= 8 && ran <= 12);
#else
	(void)ran;
	CHECK_EQ(before.threads + after.threads, 0);
#endif
}

static void take_sem(void *arg)
{
	osal_sem_wait(arg, OSAL_WAIT_FOREVER);
}

static void sleep_for(void *arg)
{
	osal_sleep_ms(*(uint32_t *)arg);
}

/* Of the threads that wait, the one whose limit ends first, and not one without a limit */
static void test_thread_waiting(void)
{
	static uint32_t early = 20, late = 40;
	osal_sem_t sem = osal_sem_create(0, 1);
	const char *name;
	uint64_t us = 0;

	CHECK(sem != NULL);
	spawn("endless", take_sem, sem, HIGH_PRIO);
	spawn("late", sleep_for, &late, HIGH_PRIO);
	spawn("early", sleep_for, &early, HIGH_PRIO);
	osal_sleep_ms(1);
	name = osal_thread_waiting(&us);
	CHECK(name != NULL && strcmp(name, "early") == 0);
	CHECK(us >= 17000 && us <= 20000);
	osal_sleep_ms(20);
	name = osal_thread_waiting(&us);
	CHECK(name != NULL && strcmp(name, "late") == 0);
	CHECK(us >= 15000 && us <= 20000);
	osal_sleep_ms(25);
	osal_sem_post(sem);
	osal_sleep_ms(5);
	osal_sem_delete(sem);
}

void test_threads(void)
{
	int before = 0, during = 0, after = 0;
	const char *current = NULL;
	bool flag = false;

	CHECK(osal_thread_create("bad", just_return, NULL, STACK_SIZE, OSAL_PRIO_COUNT) == NULL);
	CHECK(osal_thread_create("bad", NULL, NULL, STACK_SIZE, LOW_PRIO) == NULL);
	CHECK(osal_thread_create("bad", just_return, NULL, 0, LOW_PRIO) == NULL);
	/* What Zephyr runs osal's priorities at: in order, preemptible, refused out of range */
	CHECK(osal_zephyr_prio(OSAL_PRIO_HIGHEST) >= 0);
	CHECK(osal_zephyr_prio(OSAL_PRIO_LOWEST) ==
	      osal_zephyr_prio(OSAL_PRIO_HIGHEST) + OSAL_PRIO_LOWEST);
	CHECK_EQ(osal_zephyr_prio(OSAL_PRIO_COUNT), OSAL_EINVAL);

	/* A higher priority thread runs before create returns */
	spawn("high", set_flag, &flag, HIGH_PRIO);
	CHECK(flag);

	/* A lower priority thread waits until the caller blocks */
	flag = false;
	spawn("low", set_flag, &flag, LOW_PRIO);
	CHECK(!flag);
	osal_sleep_ms(1);
	CHECK(flag);

	/* Both ends of the priority range are accepted */
	flag = false;
	spawn("highest", set_flag, &flag, OSAL_PRIO_HIGHEST);
	CHECK(flag);
	flag = false;
	spawn("lowest", set_flag, &flag, OSAL_PRIO_LOWEST);
	osal_sleep_ms(1);
	CHECK(flag);

	osal_thread_foreach(find_current, &current);
	CHECK(current != NULL && strcmp(current, "runner") == 0);

	/* Threads end when their entry returns, and are cleaned up */
	osal_sleep_ms(1);
	osal_thread_foreach(count_thread, &before);
	for (int i = 0; i < 200; i++)
		spawn("short", just_return, NULL, LOW_PRIO);
	osal_thread_foreach(count_thread, &during);
	CHECK_EQ(during - before, 200);
	osal_sleep_ms(5);
	osal_thread_foreach(count_thread, &after);
	CHECK_EQ(after, before);

	test_thread_usage();
	test_thread_waiting();
}

static char s_order[8];
static int s_order_len;

static void record_order(void *arg)
{
	s_order[s_order_len++] = *(const char *)arg;
}

void test_priority_order(void)
{
	static const char b = 'b', a = 'a', c = 'c';

	s_order_len = 0;
	spawn("b", record_order, (void *)&b, 12);
	spawn("a", record_order, (void *)&a, 11);
	spawn("c", record_order, (void *)&c, 13);
	CHECK_EQ(s_order_len, 0);
	osal_sleep_ms(1);
	s_order[s_order_len] = '\0';
	CHECK(strcmp(s_order, "abc") == 0);
}
