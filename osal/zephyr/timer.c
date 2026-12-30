// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * OSAL backend for Zephyr: software timers.
 */
#include "internal.h"

struct osal_timer {
	struct osal_work *work;
	void (*cb)(void *arg);
	void *arg;
	uint32_t period_ms;
	bool periodic;
};

/* Timers are work items on the timer thread, so their callbacks run in thread context */
static void timer_fire(void *arg)
{
	struct osal_timer *t = arg;

	/* Re-armed first: the callback may stop or delete its own timer */
	if (t->periodic)
		osal_work_schedule(t->work, t->period_ms);
	t->cb(t->arg);
}

osal_timer_t osal_timer_create(void (*cb)(void *), void *arg, uint32_t period_ms, bool periodic)
{
	struct osal_timer *t;

	if (cb == NULL || period_ms == 0 || period_ms == OSAL_WAIT_FOREVER)
		return NULL;
	t = osal_malloc(sizeof(*t));
	if (t == NULL)
		return NULL;
	t->work = osal_work_create(osalz_timer_q, timer_fire, t);
	if (t->work == NULL) {
		osal_free(t);
		return NULL;
	}
	t->cb = cb;
	t->arg = arg;
	t->period_ms = period_ms;
	t->periodic = periodic;
	return t;
}

void osal_timer_delete(osal_timer_t t)
{
	if (t == NULL)
		return;
	osal_work_delete(t->work);
	osal_free(t);
}

int osal_timer_start(osal_timer_t t)
{
	if (t == NULL)
		return OSAL_EINVAL;
	return osal_work_schedule(t->work, t->period_ms);
}

int osal_timer_stop(osal_timer_t t)
{
	if (t == NULL)
		return OSAL_EINVAL;
	return osal_work_cancel(t->work);
}
