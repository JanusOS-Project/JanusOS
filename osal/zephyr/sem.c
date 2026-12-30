// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * OSAL backend for Zephyr: counting semaphores.
 */
#include "internal.h"

/* Makes the full check and the give of osal_sem_post() one step for other posters */
static struct k_spinlock s_sem_lock;

osal_sem_t osal_sem_create(uint32_t initial, uint32_t max)
{
	struct k_sem *s;

	if (max == 0 || max > 65535 || initial > max)
		return NULL;
	s = osal_malloc(sizeof(*s));
	if (s != NULL)
		k_sem_init(s, initial, max);
	return (osal_sem_t)s;
}

void osal_sem_delete(osal_sem_t s)
{
	osal_free(s);
}

int osal_sem_wait(osal_sem_t s, uint32_t timeout_ms)
{
	if (s == NULL || (k_is_in_isr() && timeout_ms != OSAL_NO_WAIT))
		return OSAL_EINVAL;
	return k_sem_take((struct k_sem *)s, osalz_timeout(timeout_ms)) == 0 ? OSAL_OK :
									       OSAL_ETIMEOUT;
}

int osal_sem_post(osal_sem_t s)
{
	struct k_sem *sem = (struct k_sem *)s;
	k_spinlock_key_t key;
	bool in_isr = k_is_in_isr();
	int ret = OSAL_OK;

	if (sem == NULL)
		return OSAL_EINVAL;

	/*
	 * Zephyr silently drops a give at the limit; the OSAL contract reports it. With the
	 * scheduler locked, a waiter woken by the give runs once it is unlocked, before return.
	 */
	if (!in_isr)
		k_sched_lock();
	key = k_spin_lock(&s_sem_lock);
	if (k_sem_count_get(sem) >= sem->limit)
		ret = OSAL_EFULL;
	else
		k_sem_give(sem);
	k_spin_unlock(&s_sem_lock, key);
	if (!in_isr)
		k_sched_unlock();
	return ret;
}
