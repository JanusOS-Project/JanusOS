// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * OSAL backend for Zephyr: event flags.
 */
#include "internal.h"

struct osal_event {
	struct k_spinlock lock;
	uint32_t set;
	sys_dlist_t waiters;
};

/* One thread waiting in osal_event_wait(), on its own stack */
struct event_waiter {
	sys_dnode_t node;
	uint32_t bits;
	uint32_t flags;
	uint32_t matched;
	bool done;
	struct k_sem sem;
};

/*
 * Our own rather than k_event: as the OSAL contract says, every waiter met by one set wakes,
 * and only then are the bits they asked to clear cleared.
 */

osal_event_t osal_event_create(void)
{
	struct osal_event *e = osal_malloc(sizeof(*e));

	if (e == NULL)
		return NULL;
	e->lock = (struct k_spinlock){};
	e->set = 0;
	sys_dlist_init(&e->waiters);
	return e;
}

void osal_event_delete(osal_event_t e)
{
	osal_free(e);
}

static bool event_met(uint32_t set, uint32_t bits, uint32_t flags)
{
	return (flags & OSAL_EVENT_ALL) ? (set & bits) == bits : (set & bits) != 0;
}

int osal_event_set(osal_event_t e, uint32_t bits)
{
	struct event_waiter *w, *tmp;
	k_spinlock_key_t key;
	bool in_isr = k_is_in_isr();
	uint32_t clear = 0;

	if (e == NULL || (bits & ~OSAL_EVENT_MASK))
		return OSAL_EINVAL;
	if (bits == 0)
		return OSAL_OK;

	/* As in osal_sem_post(): woken waiters of higher priority run once this unlocks */
	if (!in_isr)
		k_sched_lock();
	key = k_spin_lock(&e->lock);
	e->set |= bits;
	SYS_DLIST_FOR_EACH_CONTAINER_SAFE(&e->waiters, w, tmp, node) {
		if (!event_met(e->set, w->bits, w->flags))
			continue;
		w->matched = e->set & w->bits;
		w->done = true;
		if (w->flags & OSAL_EVENT_CLEAR)
			clear |= w->matched;
		sys_dlist_remove(&w->node);
		k_sem_give(&w->sem);
	}
	e->set &= ~clear;
	k_spin_unlock(&e->lock, key);
	if (!in_isr)
		k_sched_unlock();
	return OSAL_OK;
}

int osal_event_clear(osal_event_t e, uint32_t bits)
{
	k_spinlock_key_t key;

	if (e == NULL || (bits & ~OSAL_EVENT_MASK))
		return OSAL_EINVAL;
	/* Clearing never wakes anyone */
	key = k_spin_lock(&e->lock);
	e->set &= ~bits;
	k_spin_unlock(&e->lock, key);
	return OSAL_OK;
}

int osal_event_wait(osal_event_t e, uint32_t bits, uint32_t flags, uint32_t timeout_ms,
		    uint32_t *matched)
{
	struct event_waiter w;
	k_spinlock_key_t key;

	if (e == NULL || bits == 0 || (bits & ~OSAL_EVENT_MASK) ||
	    (flags & ~(OSAL_EVENT_ALL | OSAL_EVENT_CLEAR)) || k_is_in_isr())
		return OSAL_EINVAL;

	key = k_spin_lock(&e->lock);
	if (event_met(e->set, bits, flags)) {
		w.matched = e->set & bits;
		if (flags & OSAL_EVENT_CLEAR)
			e->set &= ~w.matched;
		k_spin_unlock(&e->lock, key);
		goto met;
	}
	if (timeout_ms == OSAL_NO_WAIT) {
		k_spin_unlock(&e->lock, key);
		return OSAL_ETIMEOUT;
	}
	w.bits = bits;
	w.flags = flags;
	w.done = false;
	k_sem_init(&w.sem, 0, 1);
	sys_dlist_append(&e->waiters, &w.node);
	k_spin_unlock(&e->lock, key);

	if (k_sem_take(&w.sem, osalz_timeout(timeout_ms)) != 0) {
		/* A set may have met the wait just as the timeout expired; then it counts */
		key = k_spin_lock(&e->lock);
		if (!w.done) {
			sys_dlist_remove(&w.node);
			k_spin_unlock(&e->lock, key);
			return OSAL_ETIMEOUT;
		}
		k_spin_unlock(&e->lock, key);
	}
met:
	if (matched != NULL)
		*matched = w.matched;
	return OSAL_OK;
}
