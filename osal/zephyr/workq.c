// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * OSAL backend for Zephyr: work queues.
 */
#include "internal.h"

enum work_state {
	WORK_IDLE,
	WORK_QUEUED,
	WORK_DELAYED,
};

/* Fields below fn and arg change under the queue's lock */
struct osal_work {
	struct osal_workq *q;
	void (*fn)(void *arg);
	void *arg;
	sys_dnode_t node;
	int64_t due;
	enum work_state state;
};

/*
 * Our own rather than k_work_q: Zephyr touches a work item again after its handler returns,
 * while the OSAL contract lets the handler delete its own item. The thread keeps its own
 * delayed list too, so that a timer cannot queue an item between two steps of a schedule.
 */

void osalz_workq_init(struct osal_workq *q)
{
	k_sem_init(&q->wake, 0, 1);
	q->lock = (struct k_spinlock){};
	sys_dlist_init(&q->queued);
	sys_dlist_init(&q->delayed);
}

/* Under the queue's lock: take the item off the list it is on */
static void work_unlink(struct osal_work *w)
{
	if (w->state == WORK_IDLE)
		return;
	sys_dlist_remove(&w->node);
	w->state = WORK_IDLE;
}

/*
 * The work queue thread. Each pass moves the delayed items that are due onto the queue, then
 * takes the first queued item off and runs it with the lock released. With nothing to run it
 * sleeps until the next delayed item is due, or until submit or schedule wakes it to look again.
 */
void osalz_workq_entry(void *arg)
{
	struct osal_workq *q = arg;

	/* Watched as it runs an item, idle as it waits for one (osal/wdog.h) */
	(void)osal_wdog_watch();
	for (;;) {
		k_timeout_t wait = K_FOREVER;
		void (*fn)(void *) = NULL;
		void *fn_arg = NULL;
		struct osal_work *w;
		k_spinlock_key_t key;
		int64_t now;

		key = k_spin_lock(&q->lock);
		now = k_uptime_ticks();
		while ((w = SYS_DLIST_PEEK_HEAD_CONTAINER(&q->delayed, w, node)) != NULL) {
			if (w->due > now) {
				wait = K_TIMEOUT_ABS_TICKS(w->due);
				break;
			}
			sys_dlist_remove(&w->node);
			sys_dlist_append(&q->queued, &w->node);
			w->state = WORK_QUEUED;
		}
		w = SYS_DLIST_PEEK_HEAD_CONTAINER(&q->queued, w, node);
		if (w != NULL) {
			work_unlink(w);
			/* Copied now: the item may be deleted as soon as the lock is released */
			fn = w->fn;
			fn_arg = w->arg;
		}
		k_spin_unlock(&q->lock, key);

		if (fn != NULL) {
			osal_wdog_feed();
			fn(fn_arg);
		} else {
			osal_wdog_idle();
			k_sem_take(&q->wake, wait);
			osal_wdog_feed();
		}
	}
}

osal_workq_t osal_workq_create(const char *name, size_t stack_bytes, osal_prio_t prio)
{
	struct osal_workq *q;

	if (stack_bytes == 0 || prio >= OSAL_PRIO_COUNT)
		return NULL;
	q = osal_malloc(sizeof(*q));
	if (q == NULL)
		return NULL;
	osalz_workq_init(q);
	if (osal_thread_create(name != NULL ? name : "osalwq", osalz_workq_entry, q, stack_bytes,
			       prio) == NULL) {
		osal_free(q);
		return NULL;
	}
	return q;
}

osal_work_t osal_work_create(osal_workq_t q, void (*fn)(void *), void *arg)
{
	struct osal_work *w;

	if (q == NULL || fn == NULL)
		return NULL;
	w = osal_malloc(sizeof(*w));
	if (w == NULL)
		return NULL;
	w->q = q;
	w->fn = fn;
	w->arg = arg;
	sys_dnode_init(&w->node);
	w->due = 0;
	w->state = WORK_IDLE;
	return w;
}

void osal_work_delete(osal_work_t w)
{
	if (w == NULL)
		return;
	osal_work_cancel(w);
	osal_free(w);
}

int osal_work_submit(osal_work_t w)
{
	k_spinlock_key_t key;

	if (w == NULL)
		return OSAL_EINVAL;
	key = k_spin_lock(&w->q->lock);
	if (w->state != WORK_QUEUED) {
		work_unlink(w);
		sys_dlist_append(&w->q->queued, &w->node);
		w->state = WORK_QUEUED;
	}
	k_spin_unlock(&w->q->lock, key);
	k_sem_give(&w->q->wake);
	return OSAL_OK;
}

int osal_work_schedule(osal_work_t w, uint32_t delay_ms)
{
	struct osal_work *it;
	k_spinlock_key_t key;

	if (w == NULL || delay_ms == OSAL_WAIT_FOREVER)
		return OSAL_EINVAL;
	if (delay_ms == 0)
		return osal_work_submit(w);

	key = k_spin_lock(&w->q->lock);
	work_unlink(w);
	w->due = k_uptime_ticks() + k_ms_to_ticks_ceil64(delay_ms);
	/* Sorted by due tick; an item goes after the ones due at the same tick */
	SYS_DLIST_FOR_EACH_CONTAINER(&w->q->delayed, it, node) {
		if (it->due > w->due)
			break;
	}
	if (it != NULL)
		sys_dlist_insert(&it->node, &w->node);
	else
		sys_dlist_append(&w->q->delayed, &w->node);
	w->state = WORK_DELAYED;
	k_spin_unlock(&w->q->lock, key);
	k_sem_give(&w->q->wake);
	return OSAL_OK;
}

int osal_work_cancel(osal_work_t w)
{
	k_spinlock_key_t key;

	if (w == NULL)
		return OSAL_EINVAL;
	key = k_spin_lock(&w->q->lock);
	work_unlink(w);
	k_spin_unlock(&w->q->lock, key);
	return OSAL_OK;
}
