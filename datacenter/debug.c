// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Debugging: what every topic is doing, and payloads as text.
 */
#include "dc_internal.h"

#include <stdio.h>
#include <string.h>

void dc_foreach(void (*cb)(const struct dc_topic_info *info, void *user), void *user)
{
	const struct dc_topic *const *table;
	size_t count;

	if (cb == NULL || !dc_ready())
		return;

	table = dc_table(&count);
	for (size_t i = 0; i < count; i++) {
		struct dc_topic_rt *rt = dc_rt(table[i]);
		struct dc_topic_info info = { .t = table[i] };
		osal_irq_state_t irq = osal_irq_lock();

		info.count = rt->count;
		info.has_value = rt->has_value;
		info.provided = rt->query != NULL || rt->cmd != NULL;
		for (struct dc_sub *s = rt->subs; s != NULL; s = s->next) {
			info.subscribers++;
			info.dropped += s->dropped;
		}
		osal_irq_unlock(irq);
		/* Outside the lock, so that cb may call into the data center */
		cb(&info, user);
	}
}

int dc_format(const struct dc_topic *t, const void *data, char *buf, size_t size)
{
	size_t used = 0;

	if (t == NULL || data == NULL || buf == NULL ||
	    (t->kind != DC_STATE && t->kind != DC_EVENT))
		return DC_EINVAL;
	if (size == 0)
		return DC_ENOMEM;

	buf[0] = '\0';
	for (size_t i = 0; i < t->nfields; i++) {
		const struct dc_field *f = &t->fields[i];
		int n = snprintf(buf + used, size - used, "%s%s=", i ? " " : "", f->name);

		if (n < 0 || (size_t)n >= size - used)
			return DC_ENOMEM;
		used += (size_t)n;
		if (dc_field_format(f, data, buf + used, size - used) != DC_OK)
			return DC_ENOMEM;
		used += strlen(buf + used);
	}
	return DC_OK;
}
