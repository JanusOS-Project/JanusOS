/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * State shared by the data center's source files.
 *
 * All of it is guarded by the interrupt lock (osal_irq_lock()), held only to copy payloads and
 * relink lists. User callbacks, executor kicks, allocation and timer calls happen with the lock
 * released: a kick can switch to another thread, which must not find the lists half updated.
 */
#ifndef DATACENTER_DC_INTERNAL_H
#define DATACENTER_DC_INTERNAL_H

#include "datacenter/datacenter.h"
#include "datacenter/fields.h"
#include "osal/osal.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define dc_container_of(ptr, type, member) ((type *)((char *)(ptr) - offsetof(type, member)))

/* Round n up so that what follows it in one allocation is aligned for any payload */
#define DC_ALIGN_UP(n) (((n) + _Alignof(max_align_t) - 1) & ~(_Alignof(max_align_t) - 1))

enum dc_job_type {
	DC_JOB_SUB, /* deliver a value or event to a subscription */
	DC_JOB_REQ, /* run a command handler */
	DC_JOB_DONE, /* run a command's completion callback */
};

/* Something an executor has to run; embedded in the object it belongs to */
struct dc_job {
	struct dc_job *next;
	enum dc_job_type type;
	bool queued;
};

struct dc_exec {
	void (*kick)(void *user);
	void *kick_user;
	struct dc_job *head;
	struct dc_job *tail;
	/* Link in a caller's list of executors to kick once the lock is released */
	struct dc_exec *kick_next;
	bool kick_pending;
	/* The payload being delivered, as big as the largest payload in the table */
	uint8_t *scratch;
	/* Executors made by dc_exec_create_workq() */
	osal_work_t work;
	/*
	 * What keeps it from being deleted. users counts its subscriptions, its command handlers
	 * and the calls whose completion is to run on it. It is busy while dc_exec_run() runs on
	 * it, while a kick of it is pending or under way, and while its work item is pending.
	 * kicking counts the kicks under way, as threads that publish at once kick it at once.
	 */
	uint32_t users;
	uint32_t kicking;
	bool running;
	bool work_pending;
};

struct dc_sub {
	struct dc_job job;
	const struct dc_topic *t;
	struct dc_exec *ex;
	dc_notify_fn cb;
	void *user;
	struct dc_sub *next;
	/* Event topics: queue_len payloads, oldest at head */
	uint8_t *ring;
	uint16_t head;
	uint16_t count;
	uint32_t dropped;
};

struct dc_call {
	const struct dc_topic *c;
	struct dc_exec *reply_ex;
	dc_done_fn done;
	void *user;
	osal_timer_t timer;
	struct dc_job req_job;
	struct dc_job done_job;
	/* Holders: the handler until it replies, the caller until done runs or it cancels */
	uint8_t refs;
	/* The outcome is fixed: the handler replied or the timeout expired */
	bool finished;
	bool cancelled;
	int status;
	uint8_t *args;
	uint8_t *result;
};

struct dc_topic_rt {
	/* State topics: the latest value */
	uint8_t *buf;
	bool has_value;
	uint32_t count;
	struct dc_sub *subs;
	dc_query_fn query;
	void *query_user;
	dc_command_fn cmd;
	struct dc_exec *cmd_ex;
	void *cmd_user;
};

static inline struct dc_topic_rt *dc_rt(const struct dc_topic *t)
{
	return *t->rt;
}

/* topic.c */
bool dc_ready(void);
size_t dc_max_payload(void);
const struct dc_topic *const *dc_table(size_t *count);

/* deliver.c; dc_job_push() and dc_job_remove() need the lock held */
void dc_job_push(struct dc_exec *ex, struct dc_job *job, struct dc_exec **kick_list);
void dc_job_remove(struct dc_exec *ex, struct dc_job *job);
void dc_kick(struct dc_exec *kick_list);

/* call.c; both are entered with the lock held and release it */
void dc_call_run_request(struct dc_job *job, osal_irq_state_t irq);
void dc_call_run_done(struct dc_job *job, osal_irq_state_t irq);

#endif /* DATACENTER_DC_INTERNAL_H */
