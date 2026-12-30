// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Executors and subscriptions: queuing callbacks and running them on the right thread.
 *
 * An executor has a FIFO of jobs. A job is embedded in the subscription or command call it
 * belongs to and is queued at most once, so a state subscriber published to many times before
 * it runs is queued once and then reads the newest value. Whoever turns an executor's queue
 * from empty to non-empty kicks it, after releasing the lock.
 */
#include "dc_internal.h"

#include <string.h>

/* ---------------------------------------------------------------- jobs */

/*
 * Lock held: queue a job at the back of an executor. When that turns the queue from empty to
 * non-empty, the executor goes on *kick_list, once however many jobs follow, for the caller to
 * kick after releasing the lock. The executor's own run loop passes NULL: it will find the job
 * without being kicked.
 */
void dc_job_push(struct dc_exec *ex, struct dc_job *job, struct dc_exec **kick_list)
{
	bool was_empty = ex->head == NULL;

	job->next = NULL;
	job->queued = true;
	if (was_empty)
		ex->head = job;
	else
		ex->tail->next = job;
	ex->tail = job;

	if (was_empty && kick_list != NULL && !ex->kick_pending) {
		ex->kick_pending = true;
		ex->kick_next = *kick_list;
		*kick_list = ex;
	}
}

/* Lock held: take a queued job off its executor's queue, wherever it is in it */
void dc_job_remove(struct dc_exec *ex, struct dc_job *job)
{
	struct dc_job **p;
	struct dc_job *prev = NULL;

	for (p = &ex->head; *p != NULL; prev = *p, p = &(*p)->next) {
		if (*p != job)
			continue;
		*p = job->next;
		if (ex->tail == job)
			ex->tail = prev;
		job->next = NULL;
		job->queued = false;
		return;
	}
}

/*
 * Lock released: kick every executor on a list built by dc_job_push(). Each one is taken off the
 * list under the lock before its kick, which may switch threads, so that whoever runs next can
 * put it on a list of their own again. Until the kick has returned the executor counts as
 * kicking, so that it cannot be deleted, nor what the kick's user points to, under it; other
 * threads may be kicking it as well, each counted until its own kick has returned.
 */
void dc_kick(struct dc_exec *kick_list)
{
	while (kick_list != NULL) {
		struct dc_exec *ex = kick_list;
		osal_irq_state_t irq = osal_irq_lock();

		kick_list = ex->kick_next;
		ex->kick_next = NULL;
		ex->kick_pending = false;
		ex->kicking++;
		osal_irq_unlock(irq);
		ex->kick(ex->kick_user);
		irq = osal_irq_lock();
		ex->kicking--;
		osal_irq_unlock(irq);
	}
}

/* ---------------------------------------------------------------- executors */

dc_exec_t dc_exec_create(void (*kick)(void *user), void *user)
{
	/* At least one byte, so that scratch is a valid pointer even without states or events */
	size_t scratch = dc_max_payload() ? dc_max_payload() : 1;
	struct dc_exec *ex;

	if (kick == NULL || !dc_ready())
		return NULL;

	/* The scratch buffer follows the executor in the same allocation */
	ex = osal_malloc(DC_ALIGN_UP(sizeof(*ex)) + scratch);
	if (ex == NULL)
		return NULL;
	memset(ex, 0, sizeof(*ex));
	ex->kick = kick;
	ex->kick_user = user;
	ex->scratch = (uint8_t *)ex + DC_ALIGN_UP(sizeof(*ex));
	return ex;
}

/*
 * An executor on a work queue: a kick submits its work item, and the work item drains it. The
 * item counts as pending from before it is submitted until dc_exec_run() has marked the
 * executor running, so that it is never deleted while the item is due.
 */
static void workq_kick(void *user)
{
	struct dc_exec *ex = user;
	osal_irq_state_t irq = osal_irq_lock();

	ex->work_pending = true;
	osal_irq_unlock(irq);
	osal_work_submit(ex->work);
}

static void workq_run(void *arg)
{
	dc_exec_run(arg);
}

dc_exec_t dc_exec_create_workq(osal_workq_t q)
{
	struct dc_exec *ex;

	if (q == NULL)
		return NULL;

	ex = dc_exec_create(workq_kick, NULL);
	if (ex == NULL)
		return NULL;
	ex->work = osal_work_create(q, workq_run, ex);
	if (ex->work == NULL) {
		osal_free(ex);
		return NULL;
	}
	/* Nothing can kick the executor before it is returned */
	ex->kick_user = ex;
	return ex;
}

/* Lock held, released here: hand one value or event to a subscriber */
static void run_sub(struct dc_exec *ex, struct dc_job *job, osal_irq_state_t irq)
{
	struct dc_sub *s = dc_container_of(job, struct dc_sub, job);
	const struct dc_topic *t = s->t;
	dc_notify_fn cb = s->cb;
	void *user = s->user;

	if (t->kind == DC_STATE) {
		memcpy(ex->scratch, dc_rt(t)->buf, t->size);
	} else {
		memcpy(ex->scratch, s->ring + (size_t)s->head * t->size, t->size);
		s->head = (uint16_t)((s->head + 1) % t->queue_len);
		s->count--;
		/* Back of the line, so one busy event topic does not starve the others */
		if (s->count > 0)
			dc_job_push(ex, &s->job, NULL);
	}
	osal_irq_unlock(irq);

	/* The subscription may be gone once cb starts: only copies are used from here on */
	cb(t, ex->scratch, user);
}

bool dc_exec_run_slice(dc_exec_t ex, unsigned limit, uint32_t budget_ms)
{
	osal_irq_state_t irq;
	uint32_t start = budget_ms ? osal_time_ms() : 0;
	unsigned count = 0;

	if (ex == NULL)
		return false;

	irq = osal_irq_lock();
	ex->running = true;
	/* Its work item, if it has one, is running: this */
	ex->work_pending = false;
	osal_irq_unlock(irq);
	for (;;) {
		struct dc_job *job;
		bool stop = (limit && count >= limit) ||
			    (count && budget_ms && osal_time_ms() - start >= budget_ms);

		irq = osal_irq_lock();
		job = ex->head;
		if (!job || stop) {
			/* Nothing of ex is touched after this: it may be deleted at once */
			ex->running = false;
			osal_irq_unlock(irq);
			return job != NULL;
		}
		count++;
		ex->head = job->next;
		if (ex->head == NULL)
			ex->tail = NULL;
		job->next = NULL;
		/*
		 * Off the queue before it runs, so that a publish during the callback queues it
		 * again
		 */
		job->queued = false;

		/* Each of these releases the lock before calling out */
		switch (job->type) {
		case DC_JOB_SUB:
			run_sub(ex, job, irq);
			break;
		case DC_JOB_REQ:
			dc_call_run_request(job, irq);
			break;
		case DC_JOB_DONE:
			dc_call_run_done(job, irq);
			break;
		}
	}
}

void dc_exec_run(dc_exec_t ex)
{
	(void)dc_exec_run_slice(ex, 0, 0);
}

int dc_exec_delete(dc_exec_t ex)
{
	osal_irq_state_t irq;
	bool busy;

	if (ex == NULL)
		return DC_EINVAL;

	irq = osal_irq_lock();
	busy = ex->users > 0 || ex->running || ex->kick_pending || ex->kicking > 0 ||
	       ex->work_pending;
	osal_irq_unlock(irq);
	if (busy)
		return DC_EBUSY;
	/* Neither pending nor running, so deleting the work item cannot cut a run short */
	osal_work_delete(ex->work);
	osal_free(ex);
	return DC_OK;
}

/* ---------------------------------------------------------------- subscriptions */

dc_sub_t dc_subscribe(const struct dc_topic *t, dc_exec_t ex, dc_notify_fn cb, void *user)
{
	struct dc_exec *kick = NULL;
	struct dc_topic_rt *rt;
	struct dc_sub **p;
	osal_irq_state_t irq;
	struct dc_sub *s;
	size_t ring;

	if (t == NULL || ex == NULL || cb == NULL || !dc_ready() ||
	    (t->kind != DC_STATE && t->kind != DC_EVENT))
		return NULL;

	/* An event subscription's queue follows it in the same allocation */
	ring = t->kind == DC_EVENT ? (size_t)t->queue_len * t->size : 0;
	s = osal_malloc(DC_ALIGN_UP(sizeof(*s)) + ring);
	if (s == NULL)
		return NULL;
	memset(s, 0, sizeof(*s));
	s->job.type = DC_JOB_SUB;
	s->t = t;
	s->ex = ex;
	s->cb = cb;
	s->user = user;
	if (ring)
		s->ring = (uint8_t *)s + DC_ALIGN_UP(sizeof(*s));

	rt = dc_rt(t);
	irq = osal_irq_lock();
	/* Append, so subscribers of one topic are served in the order they subscribed */
	for (p = &rt->subs; *p != NULL; p = &(*p)->next)
		;
	*p = s;
	ex->users++;
	if (t->kind == DC_STATE && rt->has_value)
		dc_job_push(ex, &s->job, &kick);
	osal_irq_unlock(irq);
	dc_kick(kick);
	return s;
}

void dc_unsubscribe(dc_sub_t s)
{
	struct dc_sub **p;
	osal_irq_state_t irq;

	if (s == NULL)
		return;

	irq = osal_irq_lock();
	for (p = &dc_rt(s->t)->subs; *p != NULL; p = &(*p)->next) {
		if (*p == s) {
			*p = s->next;
			break;
		}
	}
	if (s->job.queued)
		dc_job_remove(s->ex, &s->job);
	s->ex->users--;
	osal_irq_unlock(irq);
	/* No need to wait for a callback in progress: run_sub() is done with s before it starts */
	osal_free(s);
}

uint32_t dc_sub_dropped(dc_sub_t s)
{
	osal_irq_state_t irq;
	uint32_t n;

	if (s == NULL)
		return 0;

	irq = osal_irq_lock();
	n = s->dropped;
	osal_irq_unlock(irq);
	return n;
}
