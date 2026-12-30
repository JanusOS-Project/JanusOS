// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Queries: data read on demand from whoever provides it, on the caller's thread.
 */
#include "dc_internal.h"

int dc_query_provide(const struct dc_topic *q, dc_query_fn fn, void *user)
{
	struct dc_topic_rt *rt;
	osal_irq_state_t irq;
	int rc = DC_OK;

	if (q == NULL || fn == NULL || !dc_ready() || q->kind != DC_QUERY)
		return DC_EINVAL;

	rt = dc_rt(q);
	irq = osal_irq_lock();
	if (rt->query != NULL) {
		rc = DC_EBUSY;
	} else {
		rt->query = fn;
		rt->query_user = user;
	}
	osal_irq_unlock(irq);
	return rc;
}

int dc_query(const struct dc_topic *q, const void *key, size_t key_size, void *buf, size_t size,
	     size_t *len)
{
	struct dc_topic_rt *rt;
	osal_irq_state_t irq;
	size_t written = 0;
	dc_query_fn fn;
	void *user;
	int rc;

	if (len != NULL)
		*len = 0;
	if (q == NULL || buf == NULL || !dc_ready() || q->kind != DC_QUERY || key_size != q->size ||
	    (key_size != 0 && key == NULL))
		return DC_EINVAL;

	rt = dc_rt(q);
	irq = osal_irq_lock();
	rt->count++;
	fn = rt->query;
	user = rt->query_user;
	osal_irq_unlock(irq);
	if (fn == NULL)
		return DC_ENOENT;

	rc = fn(key_size ? key : NULL, buf, size, &written, user);
	/* A provider may report the length it wanted; the caller only learns what fit */
	if (rc == DC_OK && len != NULL)
		*len = written > size ? size : written;
	return rc;
}
