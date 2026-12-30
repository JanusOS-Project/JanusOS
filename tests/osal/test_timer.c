// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * OSAL contract tests: software timers.
 */
#include "harness.h"

struct timer_job {
	int count;
	uint32_t last_at;
	bool in_isr;
	osal_sem_t sem;
};

static void on_timer(void *arg)
{
	struct timer_job *job = arg;

	job->count++;
	job->last_at = osal_time_ms();
	job->in_isr |= osal_in_isr();
	if (job->sem != NULL)
		osal_sem_post(job->sem);
}

void test_timer(void)
{
	struct timer_job once = { 0 }, tick = { 0 }, wake = { 0 };
	osal_timer_t t;
	uint32_t t0;

	CHECK(osal_timer_create(NULL, NULL, 10, true) == NULL);
	CHECK(osal_timer_create(on_timer, NULL, 0, true) == NULL);

	/* One-shot */
	t = osal_timer_create(on_timer, &once, 30, false);
	CHECK(t != NULL);
	t0 = test_next_tick();
	CHECK_EQ(osal_timer_start(t), OSAL_OK);
	osal_sleep_ms(100);
	CHECK_EQ(once.count, 1);
	CHECK_EQ(once.last_at - t0, 30);
	CHECK(!once.in_isr);
	osal_timer_delete(t);

	/* Periodic, stop, idempotent stop, restart */
	t = osal_timer_create(on_timer, &tick, 10, true);
	CHECK_EQ(osal_timer_start(t), OSAL_OK);
	osal_sleep_ms(105);
	/* At 10, 20, ... 100 ms */
	CHECK_EQ(tick.count, 10);
	CHECK_EQ(osal_timer_stop(t), OSAL_OK);
	osal_sleep_ms(50);
	CHECK_EQ(tick.count, 10);
	CHECK_EQ(osal_timer_stop(t), OSAL_OK);
	CHECK_EQ(osal_timer_start(t), OSAL_OK);
	osal_sleep_ms(25);
	CHECK_EQ(tick.count, 12);
	osal_timer_delete(t);

	/* A callback can wake a thread */
	wake.sem = osal_sem_create(0, 1);
	t = osal_timer_create(on_timer, &wake, 40, false);
	t0 = test_next_tick();
	CHECK_EQ(osal_timer_start(t), OSAL_OK);
	CHECK_EQ(osal_sem_wait(wake.sem, OSAL_WAIT_FOREVER), OSAL_OK);
	CHECK_EQ(osal_time_ms() - t0, 40);
	osal_timer_delete(t);
	osal_sem_delete(wake.sem);
}
