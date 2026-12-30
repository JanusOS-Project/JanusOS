// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Commands: a call travels to the handler's executor, the reply or a timeout travels back to
 * the caller's.
 *
 * A call is one allocation holding the arguments and room for the result. It is freed when its
 * last holder lets go: the handler when it replies, the caller when its completion has run or
 * it cancelled, and dc_call() itself while it is still setting the call up. The timeout timer is
 * only stopped and deleted from threads; its callback never frees anything.
 */
#include "dc_internal.h"

#include <string.h>

/* Let go of one hold on a call; the last one deletes its timer and frees it */
static void call_put(struct dc_call *call)
{
	osal_irq_state_t irq = osal_irq_lock();
	bool last = --call->refs == 0;

	osal_irq_unlock(irq);
	if (!last)
		return;
	osal_timer_delete(call->timer);
	osal_free(call);
}

/* Lock held: fix the outcome, and queue the completion if someone is still waiting for it */
static void finish(struct dc_call *call, int status, struct dc_exec **kick)
{
	call->finished = true;
	call->status = status;
	if (call->done != NULL && !call->cancelled)
		dc_job_push(call->reply_ex, &call->done_job, kick);
}

/*
 * Timer callback, on the timer thread. It takes no hold of its own: every last call_put() comes
 * after osal_timer_stop(), and the timer thread runs above all OSAL threads on a single core, so
 * once the timer has expired this runs, and is done with the call, before any thread can free it.
 */
static void call_timeout(void *arg)
{
	struct dc_call *call = arg;
	struct dc_exec *kick = NULL;
	osal_irq_state_t irq = osal_irq_lock();

	if (!call->finished)
		finish(call, DC_ETIMEOUT, &kick);
	osal_irq_unlock(irq);
	dc_kick(kick);
}

int dc_command_handle(const struct dc_topic *c, dc_exec_t ex, dc_command_fn fn, void *user)
{
	struct dc_topic_rt *rt;
	osal_irq_state_t irq;
	int rc = DC_OK;

	if (c == NULL || ex == NULL || fn == NULL || !dc_ready() || c->kind != DC_COMMAND)
		return DC_EINVAL;

	rt = dc_rt(c);
	irq = osal_irq_lock();
	if (rt->cmd != NULL) {
		rc = DC_EBUSY;
	} else {
		rt->cmd = fn;
		rt->cmd_ex = ex;
		rt->cmd_user = user;
		ex->users++;
	}
	osal_irq_unlock(irq);
	return rc;
}

int dc_call(const struct dc_topic *c, const void *args, size_t size, dc_exec_t reply_ex,
	    dc_done_fn done, void *user, uint32_t timeout_ms, dc_call_t *out)
{
	struct dc_exec *kick = NULL;
	struct dc_topic_rt *rt;
	struct dc_call *call;
	osal_irq_state_t irq;
	size_t args_room;
	bool handled;

	if (c == NULL || !dc_ready() || c->kind != DC_COMMAND || size != c->size ||
	    (size != 0 && args == NULL) || (done != NULL && reply_ex == NULL) || timeout_ms == 0)
		return DC_EINVAL;

	/* Handlers are never removed, so the answer stays true */
	rt = dc_rt(c);
	irq = osal_irq_lock();
	handled = rt->cmd != NULL;
	osal_irq_unlock(irq);
	if (!handled)
		return DC_ENOENT;

	/* One allocation: the call, the arguments, then room for the result */
	args_room = DC_ALIGN_UP(c->size);
	call = osal_malloc(DC_ALIGN_UP(sizeof(*call)) + args_room + c->reply_size);
	if (call == NULL)
		return DC_ENOMEM;
	memset(call, 0, sizeof(*call));
	call->c = c;
	call->reply_ex = reply_ex;
	call->done = done;
	call->user = user;
	call->req_job.type = DC_JOB_REQ;
	call->done_job.type = DC_JOB_DONE;
	/* Holds: the handler's, the caller's if it waits for done, and ours until it is queued */
	call->refs = 1 + (done != NULL) + 1;
	if (c->size) {
		call->args = (uint8_t *)call + DC_ALIGN_UP(sizeof(*call));
		memcpy(call->args, args, c->size);
	}
	if (c->reply_size)
		call->result = (uint8_t *)call + DC_ALIGN_UP(sizeof(*call)) + args_room;

	if (done != NULL && timeout_ms != DC_NO_TIMEOUT) {
		call->timer = osal_timer_create(call_timeout, call, timeout_ms, false);
		if (call->timer == NULL) {
			osal_free(call);
			return DC_ENOMEM;
		}
		/* Started before the handler can see the call, so it cannot be freed under us */
		osal_timer_start(call->timer);
	}

	irq = osal_irq_lock();
	rt->count++;
	/* Given back once the completion has run, or the call is cancelled */
	if (done != NULL)
		reply_ex->users++;
	if (out != NULL)
		*out = call;
	dc_job_push(rt->cmd_ex, &call->req_job, &kick);
	osal_irq_unlock(irq);
	dc_kick(kick);
	call_put(call);
	return DC_OK;
}

void dc_call_cancel(dc_call_t call)
{
	osal_irq_state_t irq;

	/* Without done the caller has no hold to give back, and nothing to stop */
	if (call == NULL || call->done == NULL)
		return;

	irq = osal_irq_lock();
	if (call->cancelled) {
		osal_irq_unlock(irq);
		return;
	}
	call->cancelled = true;
	if (call->done_job.queued)
		dc_job_remove(call->reply_ex, &call->done_job);
	call->reply_ex->users--;
	osal_irq_unlock(irq);
	osal_timer_stop(call->timer);
	/* The caller's hold: its completion will never run */
	call_put(call);
}

int dc_reply(dc_call_t call, int status, const void *result)
{
	struct dc_exec *kick = NULL;
	osal_irq_state_t irq;
	size_t len;

	if (call == NULL)
		return DC_EINVAL;
	len = status == DC_OK ? call->c->reply_size : 0;
	if (len != 0 && result == NULL)
		return DC_EINVAL;

	irq = osal_irq_lock();
	/* After a timeout the reply is dropped, but the handler's hold is let go all the same */
	if (!call->finished) {
		if (len)
			memcpy(call->result, result, len);
		finish(call, status, &kick);
	}
	osal_irq_unlock(irq);
	osal_timer_stop(call->timer);
	dc_kick(kick);
	/* The handler's hold */
	call_put(call);
	return DC_OK;
}

/*
 * Executor job: run the handler. The arguments live in the call, which the handler's hold keeps
 * alive until it replies.
 */
void dc_call_run_request(struct dc_job *job, osal_irq_state_t irq)
{
	struct dc_call *call = dc_container_of(job, struct dc_call, req_job);
	struct dc_topic_rt *rt = dc_rt(call->c);
	dc_command_fn fn = rt->cmd;
	void *user = rt->cmd_user;

	osal_irq_unlock(irq);
	fn(call, call->args, user);
}

/* Executor job: run the completion, then let go of the caller's hold */
void dc_call_run_done(struct dc_job *job, osal_irq_state_t irq)
{
	struct dc_call *call = dc_container_of(job, struct dc_call, done_job);
	const void *result = call->status == DC_OK ? call->result : NULL;

	/* Off the queue already: the executor is not needed for the call any more */
	call->reply_ex->users--;
	osal_irq_unlock(irq);
	call->done(call->status, result, call->user);
	call_put(call);
}
