// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * OSAL contract tests: work queues.
 */
#include "harness.h"

#include <string.h>

struct work_job {
	char tag;
	uint32_t block_ms;
	int resubmit;
	bool delete_self;
	osal_work_t self;
	int count;
	uint32_t at[4];
	const char *thread;
};

static char s_work_order[8];
static int s_work_order_len;

/* Note when and on which thread it ran, then block, resubmit or delete itself as asked */
static void work_fn(void *arg)
{
	struct work_job *job = arg;

	if (job->count < 4)
		job->at[job->count] = osal_time_ms();
	job->count++;
	osal_thread_foreach(find_current, &job->thread);
	if (job->tag)
		s_work_order[s_work_order_len++] = job->tag;
	if (job->block_ms)
		osal_sleep_ms(job->block_ms);
	if (job->resubmit > 0) {
		job->resubmit--;
		osal_work_submit(job->self);
	}
	if (job->delete_self)
		osal_work_delete(job->self);
}

static void submit_from_timer(void *arg)
{
	osal_work_submit(arg);
}

static bool work_order_is(const char *expected)
{
	s_work_order[s_work_order_len] = '\0';
	return strcmp(s_work_order, expected) == 0;
}

void test_work(void)
{
	struct work_job a = { 0 }, b = { 0 }, c = { 0 };
	osal_workq_t low, high;
	osal_work_t wa, wb, wc;
	osal_timer_t t;
	uint32_t t0;

	CHECK(osal_workq_create("bad", 0, LOW_PRIO) == NULL);
	CHECK(osal_workq_create("bad", STACK_SIZE, OSAL_PRIO_COUNT) == NULL);
	low = osal_workq_create("wq_low", STACK_SIZE, LOW_PRIO);
	high = osal_workq_create("wq_high", STACK_SIZE, HIGH_PRIO);
	CHECK(low != NULL && high != NULL);
	CHECK(osal_work_create(NULL, work_fn, &a) == NULL);
	CHECK(osal_work_create(low, NULL, &a) == NULL);
	CHECK_EQ(osal_work_submit(NULL), OSAL_EINVAL);
	CHECK_EQ(osal_work_schedule(NULL, 1), OSAL_EINVAL);
	CHECK_EQ(osal_work_cancel(NULL), OSAL_EINVAL);

	/* A higher priority queue runs the item on its thread before submit returns */
	wa = osal_work_create(high, work_fn, &a);
	CHECK(wa != NULL);
	CHECK_EQ(osal_work_submit(wa), OSAL_OK);
	CHECK_EQ(a.count, 1);
	CHECK(a.thread != NULL && strcmp(a.thread, "wq_high") == 0);
	CHECK_EQ(osal_work_schedule(wa, OSAL_WAIT_FOREVER), OSAL_EINVAL);
	osal_work_delete(wa);

	/* A pending item submitted again runs once; items run in the order they became due */
	a = (struct work_job){ .tag = 'a' };
	b = (struct work_job){ .tag = 'b' };
	c = (struct work_job){ .tag = 'c' };
	wa = osal_work_create(low, work_fn, &a);
	wb = osal_work_create(low, work_fn, &b);
	wc = osal_work_create(low, work_fn, &c);
	CHECK(wa != NULL && wb != NULL && wc != NULL);
	s_work_order_len = 0;
	CHECK_EQ(osal_work_submit(wb), OSAL_OK);
	CHECK_EQ(osal_work_submit(wa), OSAL_OK);
	CHECK_EQ(osal_work_submit(wb), OSAL_OK);
	CHECK_EQ(osal_work_submit(wc), OSAL_OK);
	CHECK_EQ(a.count, 0);
	osal_sleep_ms(1);
	/* b's second submit leaves it where it was in the queue */
	CHECK(work_order_is("bac"));
	CHECK_EQ(a.count + b.count + c.count, 3);
	CHECK(a.thread != NULL && strcmp(a.thread, "wq_low") == 0);

	/* A delayed item runs on time; scheduling it again restarts the delay */
	a = (struct work_job){ 0 };
	t0 = test_next_tick();
	CHECK_EQ(osal_work_schedule(wa, 30), OSAL_OK);
	osal_sleep_ms(10);
	CHECK_EQ(osal_work_schedule(wa, 30), OSAL_OK);
	osal_sleep_ms(100);
	CHECK_EQ(a.count, 1);
	/* Scheduled again at 10 ms for another 30 */
	CHECK_EQ(a.at[0] - t0, 40);

	/* Submitting drops a pending delay, and a delay of 0 is a submit */
	a = (struct work_job){ 0 };
	t0 = test_next_tick();
	CHECK_EQ(osal_work_schedule(wa, 50), OSAL_OK);
	CHECK_EQ(osal_work_submit(wa), OSAL_OK);
	osal_sleep_ms(100);
	CHECK_EQ(a.count, 1);
	CHECK_EQ(a.at[0] - t0, 0);
	t0 = test_next_tick();
	CHECK_EQ(osal_work_schedule(wa, 0), OSAL_OK);
	osal_sleep_ms(1);
	CHECK_EQ(a.count, 2);
	CHECK_EQ(a.at[1] - t0, 0);

	/* Delayed items run in due order, whatever order they were scheduled in */
	a = (struct work_job){ .tag = 'a' };
	b = (struct work_job){ .tag = 'b' };
	s_work_order_len = 0;
	t0 = test_next_tick();
	CHECK_EQ(osal_work_schedule(wa, 20), OSAL_OK);
	CHECK_EQ(osal_work_schedule(wb, 10), OSAL_OK);
	osal_sleep_ms(30);
	CHECK(work_order_is("ba"));
	CHECK_EQ(b.at[0] - t0, 10);
	CHECK_EQ(a.at[0] - t0, 20);

	/* Cancelled items do not run, delayed or due; cancelling an idle item is fine */
	a = (struct work_job){ 0 };
	b = (struct work_job){ 0 };
	CHECK_EQ(osal_work_schedule(wa, 20), OSAL_OK);
	CHECK_EQ(osal_work_submit(wb), OSAL_OK);
	CHECK_EQ(osal_work_cancel(wa), OSAL_OK);
	CHECK_EQ(osal_work_cancel(wb), OSAL_OK);
	osal_sleep_ms(50);
	CHECK_EQ(a.count + b.count, 0);
	CHECK_EQ(osal_work_cancel(wa), OSAL_OK);

	/* An item may block and resubmit itself; it then runs again after it returns */
	a = (struct work_job){ .block_ms = 10, .resubmit = 2, .self = wa };
	t0 = test_next_tick();
	CHECK_EQ(osal_work_submit(wa), OSAL_OK);
	osal_sleep_ms(100);
	CHECK_EQ(a.count, 3);
	/* Each run blocks for 10 ms, so the three start at 0, 10 and 20 */
	CHECK_EQ(a.at[2] - t0, 20);

	/* A blocking item delays the next one on its queue */
	a = (struct work_job){ .block_ms = 15 };
	b = (struct work_job){ 0 };
	t0 = test_next_tick();
	CHECK_EQ(osal_work_submit(wa), OSAL_OK);
	CHECK_EQ(osal_work_submit(wb), OSAL_OK);
	osal_sleep_ms(50);
	CHECK_EQ(b.at[0] - t0, 15);

	/* Submitting from a timer callback */
	b = (struct work_job){ 0 };
	t = osal_timer_create(submit_from_timer, wb, 25, false);
	t0 = test_next_tick();
	CHECK_EQ(osal_timer_start(t), OSAL_OK);
	osal_sleep_ms(50);
	CHECK_EQ(b.count, 1);
	CHECK_EQ(b.at[0] - t0, 25);
	osal_timer_delete(t);

	/* A deleted item does not run, and an item may delete itself */
	b = (struct work_job){ 0 };
	CHECK_EQ(osal_work_schedule(wb, 10), OSAL_OK);
	osal_work_delete(wb);
	c = (struct work_job){ .delete_self = true, .self = wc };
	CHECK_EQ(osal_work_submit(wc), OSAL_OK);
	osal_sleep_ms(30);
	CHECK_EQ(b.count, 0);
	CHECK_EQ(c.count, 1);

	osal_work_delete(wa);
	osal_work_delete(NULL);
}
