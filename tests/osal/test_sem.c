// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * OSAL contract tests: counting semaphores.
 */
#include "harness.h"

struct sem_job {
	osal_sem_t s;
	bool woke;
};

static void sem_waiter(void *arg)
{
	struct sem_job *job = arg;

	osal_sem_wait(job->s, OSAL_WAIT_FOREVER);
	job->woke = true;
}

void test_sem(void)
{
	struct sem_job job = { 0 };
	osal_sem_t s;
	uint32_t t0;

	/* A maximum of 0, a start above the maximum, a maximum above 65535 */
	CHECK(osal_sem_create(0, 0) == NULL);
	CHECK(osal_sem_create(5, 3) == NULL);
	CHECK(osal_sem_create(0, 65536) == NULL);

	s = osal_sem_create(2, 3);
	CHECK(s != NULL);
	CHECK_EQ(osal_sem_wait(s, OSAL_NO_WAIT), OSAL_OK);
	CHECK_EQ(osal_sem_wait(s, OSAL_NO_WAIT), OSAL_OK);
	CHECK_EQ(osal_sem_wait(s, OSAL_NO_WAIT), OSAL_ETIMEOUT);

	t0 = test_next_tick();
	CHECK_EQ(osal_sem_wait(s, 25), OSAL_ETIMEOUT);
	CHECK_EQ(osal_time_ms() - t0, 25);

	CHECK_EQ(osal_sem_post(s), OSAL_OK);
	CHECK_EQ(osal_sem_post(s), OSAL_OK);
	CHECK_EQ(osal_sem_post(s), OSAL_OK);
	CHECK_EQ(osal_sem_post(s), OSAL_EFULL);
	for (int i = 0; i < 3; i++)
		CHECK_EQ(osal_sem_wait(s, OSAL_NO_WAIT), OSAL_OK);

	/* Posting wakes a higher priority waiter before post returns */
	job.s = s;
	spawn("semwait", sem_waiter, &job, HIGH_PRIO);
	CHECK(!job.woke);
	CHECK_EQ(osal_sem_post(s), OSAL_OK);
	CHECK(job.woke);

	osal_sem_delete(s);
}
