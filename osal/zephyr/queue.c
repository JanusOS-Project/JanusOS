// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * OSAL backend for Zephyr: message queues.
 */
#include "internal.h"

struct osal_queue {
	struct k_msgq mq;
	/* The items, from the heap */
	char *buf;
};

osal_queue_t osal_queue_create(size_t item_size, size_t capacity)
{
	struct osal_queue *q;

	if (item_size == 0 || capacity == 0 || capacity > UINT32_MAX)
		return NULL;
	if (item_size > SIZE_MAX / capacity)
		return NULL;
	q = osal_malloc(sizeof(*q));
	if (q == NULL)
		return NULL;
	q->buf = osal_malloc(item_size * capacity);
	if (q->buf == NULL) {
		osal_free(q);
		return NULL;
	}
	k_msgq_init(&q->mq, q->buf, item_size, (uint32_t)capacity);
	return q;
}

void osal_queue_delete(osal_queue_t q)
{
	if (q == NULL)
		return;
	k_msgq_cleanup(&q->mq);
	osal_free(q->buf);
	osal_free(q);
}

int osal_queue_send(osal_queue_t q, const void *item, uint32_t timeout_ms)
{
	if (q == NULL || item == NULL || (k_is_in_isr() && timeout_ms != OSAL_NO_WAIT))
		return OSAL_EINVAL;
	/* Full with no time left to wait is a timeout like any other */
	return k_msgq_put(&q->mq, item, osalz_timeout(timeout_ms)) == 0 ? OSAL_OK : OSAL_ETIMEOUT;
}

int osal_queue_recv(osal_queue_t q, void *item, uint32_t timeout_ms)
{
	if (q == NULL || item == NULL || (k_is_in_isr() && timeout_ms != OSAL_NO_WAIT))
		return OSAL_EINVAL;
	return k_msgq_get(&q->mq, item, osalz_timeout(timeout_ms)) == 0 ? OSAL_OK : OSAL_ETIMEOUT;
}
