// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * OSAL contract tests: mutexes.
 */
#include "harness.h"

struct mutex_job {
	osal_mutex_t m;
	osal_sem_t done;
	uint32_t timeout_ms;
	int result;
	uint32_t at;
};

/* Lock from another thread: note the result and how long it took, unlock, signal done */
static void mutex_lock_job(void *arg)
{
	struct mutex_job *job = arg;
	uint32_t t0 = test_next_tick();

	job->result = osal_mutex_lock(job->m, job->timeout_ms);
	job->at = osal_time_ms() - t0;
	if (job->result == OSAL_OK)
		osal_mutex_unlock(job->m);
	osal_sem_post(job->done);
}

static void mutex_unlock_job(void *arg)
{
	struct mutex_job *job = arg;

	job->result = osal_mutex_unlock(job->m);
	osal_sem_post(job->done);
}

void test_mutex(void)
{
	osal_mutex_t m = osal_mutex_create();
	osal_sem_t done = osal_sem_create(0, 1);
	struct mutex_job job;

	CHECK(m != NULL && done != NULL);

	CHECK_EQ(osal_mutex_lock(m, OSAL_WAIT_FOREVER), OSAL_OK);
	/* Not recursive: locking twice is an error rather than a deadlock */
	CHECK_EQ(osal_mutex_lock(m, OSAL_NO_WAIT), OSAL_EINVAL);
	CHECK_EQ(osal_mutex_unlock(m), OSAL_OK);
	CHECK_EQ(osal_mutex_unlock(m), OSAL_EINVAL);

	/* A waiter gets the mutex as soon as the holder releases it */
	job = (struct mutex_job){ .m = m, .done = done, .timeout_ms = 50 };
	CHECK_EQ(osal_mutex_lock(m, OSAL_WAIT_FOREVER), OSAL_OK);
	spawn("waiter", mutex_lock_job, &job, HIGH_PRIO);
	osal_sleep_ms(20);
	CHECK_EQ(osal_mutex_unlock(m), OSAL_OK);
	CHECK_EQ(osal_sem_wait(done, OSAL_WAIT_FOREVER), OSAL_OK);
	CHECK_EQ(job.result, OSAL_OK);
	CHECK_EQ(job.at, 20);

	/* Timed and immediate attempts on a held mutex time out */
	CHECK_EQ(osal_mutex_lock(m, OSAL_WAIT_FOREVER), OSAL_OK);
	job = (struct mutex_job){ .m = m, .done = done, .timeout_ms = 30 };
	spawn("timeout", mutex_lock_job, &job, HIGH_PRIO);
	CHECK_EQ(osal_sem_wait(done, OSAL_WAIT_FOREVER), OSAL_OK);
	CHECK_EQ(job.result, OSAL_ETIMEOUT);
	CHECK_EQ(job.at, 30);
	job = (struct mutex_job){ .m = m, .done = done, .timeout_ms = OSAL_NO_WAIT };
	spawn("trylock", mutex_lock_job, &job, HIGH_PRIO);
	CHECK_EQ(osal_sem_wait(done, OSAL_WAIT_FOREVER), OSAL_OK);
	CHECK_EQ(job.result, OSAL_ETIMEOUT);
	CHECK_EQ(job.at, 0);

	/* Only the holder may unlock */
	job = (struct mutex_job){ .m = m, .done = done };
	spawn("thief", mutex_unlock_job, &job, HIGH_PRIO);
	CHECK_EQ(osal_sem_wait(done, OSAL_WAIT_FOREVER), OSAL_OK);
	CHECK_EQ(job.result, OSAL_EINVAL);
	CHECK_EQ(osal_mutex_unlock(m), OSAL_OK);

	osal_mutex_delete(m);
	osal_sem_delete(done);
}
