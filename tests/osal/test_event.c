// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * OSAL contract tests: event flags.
 */
#include "harness.h"

struct event_job {
	osal_event_t e;
	uint32_t bits;
	uint32_t flags;
	uint32_t delay_ms;
	int result;
	uint32_t matched;
	bool woke;
};

static void event_waiter(void *arg)
{
	struct event_job *job = arg;

	job->result =
		osal_event_wait(job->e, job->bits, job->flags, OSAL_WAIT_FOREVER, &job->matched);
	job->woke = true;
}

static void delayed_set(void *arg)
{
	struct event_job *job = arg;

	osal_sleep_ms(job->delay_ms);
	osal_event_set(job->e, job->bits);
}

void test_event(void)
{
	struct event_job a = { 0 }, b = { 0 }, late = { 0 };
	uint32_t got, t0;
	osal_event_t e;

	e = osal_event_create();
	CHECK(e != NULL);

	CHECK_EQ(osal_event_wait(e, 0, 0, OSAL_NO_WAIT, NULL), OSAL_EINVAL);
	/* Only bits 0 to 23 are flags, and unknown wait options are refused */
	CHECK_EQ(osal_event_wait(e, 1u << 24, 0, OSAL_NO_WAIT, NULL), OSAL_EINVAL);
	CHECK_EQ(osal_event_wait(e, 1, 1u << 2, OSAL_NO_WAIT, NULL), OSAL_EINVAL);
	CHECK_EQ(osal_event_set(e, 1u << 24), OSAL_EINVAL);
	CHECK_EQ(osal_event_clear(e, 1u << 31), OSAL_EINVAL);
	CHECK_EQ(osal_event_set(NULL, 1), OSAL_EINVAL);
	CHECK_EQ(osal_event_set(e, 0), OSAL_OK);
	CHECK_EQ(osal_event_clear(e, 0), OSAL_OK);

	/* Any: only the requested bits that are set are reported; without CLEAR they stay */
	CHECK_EQ(osal_event_set(e, 0x5), OSAL_OK);
	got = 0;
	CHECK_EQ(osal_event_wait(e, 0x6, 0, OSAL_NO_WAIT, &got), OSAL_OK);
	CHECK_EQ(got, 0x4);
	got = 0;
	CHECK_EQ(osal_event_wait(e, 0x6, OSAL_EVENT_CLEAR, OSAL_NO_WAIT, &got), OSAL_OK);
	CHECK_EQ(got, 0x4);
	CHECK_EQ(osal_event_wait(e, 0x4, 0, OSAL_NO_WAIT, NULL), OSAL_ETIMEOUT);
	CHECK_EQ(osal_event_wait(e, 0x1, 0, OSAL_NO_WAIT, NULL), OSAL_OK);

	/* All: a partial match times out, exactly, and leaves matched untouched */
	got = 0xAA;
	CHECK_EQ(osal_event_wait(e, 0x3, OSAL_EVENT_ALL, OSAL_NO_WAIT, &got), OSAL_ETIMEOUT);
	t0 = test_next_tick();
	CHECK_EQ(osal_event_wait(e, 0x3, OSAL_EVENT_ALL, 20, &got), OSAL_ETIMEOUT);
	CHECK_EQ(osal_time_ms() - t0, 20);
	CHECK_EQ(got, 0xAA);
	CHECK_EQ(osal_event_set(e, 0x2), OSAL_OK);
	CHECK_EQ(osal_event_wait(e, 0x3, OSAL_EVENT_ALL | OSAL_EVENT_CLEAR, OSAL_NO_WAIT, &got),
		 OSAL_OK);
	CHECK_EQ(got, 0x3);

	/* clear drops only the given bits */
	CHECK_EQ(osal_event_set(e, 0x30), OSAL_OK);
	CHECK_EQ(osal_event_clear(e, 0x10), OSAL_OK);
	CHECK_EQ(osal_event_wait(e, 0x10, 0, OSAL_NO_WAIT, NULL), OSAL_ETIMEOUT);
	CHECK_EQ(osal_event_wait(e, 0x20, OSAL_EVENT_CLEAR, OSAL_NO_WAIT, NULL), OSAL_OK);

	/* An all-waiter wakes on the last bit, before set returns */
	a = (struct event_job){ .e = e, .bits = 0x300, .flags = OSAL_EVENT_ALL | OSAL_EVENT_CLEAR };
	spawn("evall", event_waiter, &a, HIGH_PRIO);
	CHECK_EQ(osal_event_set(e, 0x100), OSAL_OK);
	CHECK(!a.woke);
	CHECK_EQ(osal_event_set(e, 0x200), OSAL_OK);
	CHECK(a.woke);
	CHECK_EQ(a.result, OSAL_OK);
	CHECK_EQ(a.matched, 0x300);

	/* Two waiters clearing the same bit both wake; the bit is cleared afterwards */
	a = (struct event_job){ .e = e, .bits = 0x1000, .flags = OSAL_EVENT_CLEAR };
	b = a;
	spawn("eva", event_waiter, &a, HIGH_PRIO);
	spawn("evb", event_waiter, &b, HIGH_PRIO + 1);
	CHECK_EQ(osal_event_set(e, 0x1000), OSAL_OK);
	CHECK(a.woke && b.woke);
	CHECK_EQ(a.matched, 0x1000);
	CHECK_EQ(b.matched, 0x1000);
	CHECK_EQ(osal_event_wait(e, 0x1000, 0, OSAL_NO_WAIT, NULL), OSAL_ETIMEOUT);

	/* A blocked waiter wakes when another thread sets the bit */
	late = (struct event_job){ .e = e, .bits = 0x8000, .delay_ms = 10 };
	spawn("evset", delayed_set, &late, LOW_PRIO);
	t0 = test_next_tick();
	CHECK_EQ(osal_event_wait(e, 0x8000, OSAL_EVENT_CLEAR, 40, &got), OSAL_OK);
	CHECK_EQ(osal_time_ms() - t0, 10);
	CHECK_EQ(got, 0x8000);

	osal_event_delete(e);
	osal_event_delete(NULL);
}
