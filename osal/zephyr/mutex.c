// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * OSAL backend for Zephyr: mutexes.
 */
#include "internal.h"

osal_mutex_t osal_mutex_create(void)
{
	struct k_mutex *m = osal_malloc(sizeof(*m));

	if (m != NULL)
		k_mutex_init(m);
	return (osal_mutex_t)m;
}

void osal_mutex_delete(osal_mutex_t m)
{
	osal_free(m);
}

int osal_mutex_lock(osal_mutex_t m, uint32_t timeout_ms)
{
	struct k_mutex *mx = (struct k_mutex *)m;

	/* Zephyr mutexes are recursive, the OSAL contract is not */
	if (mx == NULL || k_is_in_isr() || mx->owner == k_current_get())
		return OSAL_EINVAL;
	return k_mutex_lock(mx, osalz_timeout(timeout_ms)) == 0 ? OSAL_OK : OSAL_ETIMEOUT;
}

int osal_mutex_unlock(osal_mutex_t m)
{
	struct k_mutex *mx = (struct k_mutex *)m;

	if (mx == NULL || k_is_in_isr() || mx->owner != k_current_get())
		return OSAL_EINVAL;
	return k_mutex_unlock(mx) == 0 ? OSAL_OK : OSAL_ERROR;
}
