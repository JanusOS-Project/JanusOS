// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Topic table: checking, setup, lookup by name, and publishing and reading payloads.
 */
#include "dc_internal.h"
#include "osal/log.h"

#include <string.h>

LOG_MODULE_DECLARE(dc, CONFIG_JANUS_DC_LOG_LEVEL);

static const struct dc_topic *const *s_table;
static size_t s_count;
static size_t s_max_payload;

/* Open addressing hash of the names, a power of two at least twice the table */
static const struct dc_topic **s_index;
static size_t s_index_size;

bool dc_ready(void)
{
	return s_table != NULL;
}

/* Largest state or event payload: each executor copies one into its scratch buffer */
size_t dc_max_payload(void)
{
	return s_max_payload;
}

const struct dc_topic *const *dc_table(size_t *count)
{
	*count = s_count;
	return s_table;
}

/* ---------------------------------------------------------------- checking */

/* 32-bit FNV-1a; the two constants are its offset basis and its prime */
static uint32_t name_hash(const char *s)
{
	uint32_t h = 2166136261u;

	while (*s) {
		h ^= (uint8_t)*s++;
		h *= 16777619u;
	}
	return h;
}

static bool type_size_ok(const struct dc_field *f)
{
	switch (f->type) {
	case DC_BOOL:
	case DC_U8:
	case DC_S8:
		return f->size == 1;
	case DC_U16:
	case DC_S16:
		return f->size == 2;
	case DC_U32:
	case DC_S32:
		return f->size == 4;
	case DC_STR:
		/* At least room for the terminator */
		return f->size >= 1;
	case DC_U16S:
		return f->size >= 2 && f->size % 2 == 0;
	}
	return false;
}

/* Say why a topic is rejected; returns DC_EINVAL for the caller to pass on */
static int bad(const struct dc_topic *t, const char *why)
{
	LOG_INF("%s: %s", t->name ? t->name : "(no name)", why);
	return DC_EINVAL;
}

/* The field table of t, describing a payload of size bytes */
static int check_fields(const struct dc_topic *t, size_t size)
{
	if (t->fields == NULL || t->nfields == 0)
		return bad(t, "a payload needs a field table");

	for (size_t i = 0; i < t->nfields; i++) {
		const struct dc_field *f = &t->fields[i];

		if (f->name == NULL || f->name[0] == '\0')
			return bad(t, "a field has no name");
		if (!type_size_ok(f))
			return bad(t, "a field size does not match its type");
		if ((size_t)f->offset + f->size > size)
			return bad(t, "a field lies outside the payload");
		for (size_t j = 0; j < i; j++) {
			if (strcmp(t->fields[j].name, f->name) == 0)
				return bad(t, "two fields have the same name");
		}
	}
	return DC_OK;
}

static int check_topic(const struct dc_topic *t)
{
	if (t->name == NULL || t->name[0] == '\0')
		return bad(t, "no name");
	if (t->rt == NULL)
		return bad(t, "not made by a DC_*_DEFINE macro");

	switch (t->kind) {
	case DC_EVENT:
		if (t->queue_len == 0)
			return bad(t, "an event queue needs room for at least one event");
		/* fall through */
	case DC_STATE:
		if (t->size == 0)
			return bad(t, "empty payload");
		return check_fields(t, t->size);
	case DC_COMMAND:
		/* Arguments are opaque bytes unless the command describes them */
		if (t->fields == NULL && t->nfields == 0 && !t->masked)
			return DC_OK;
		if (t->size == 0)
			return bad(t, "a field table for no arguments");
		if (!t->masked)
			return check_fields(t, t->size);
		/* One bit of the uint32_t mask per field; the fields describe what follows it */
		if (t->nfields > 32)
			return bad(t, "a set command has more than 32 fields");
		if (t->size < sizeof(uint32_t))
			return bad(t, "a set command has no room for its mask");
		return check_fields(t, t->size - sizeof(uint32_t));
	case DC_QUERY:
		/* Keys and results are opaque bytes: no fields to check */
		return DC_OK;
	}
	return bad(t, "unknown kind");
}

int dc_table_check(const struct dc_topic *const *table, size_t count)
{
	if (table == NULL)
		return DC_EINVAL;

	for (size_t i = 0; i < count; i++) {
		if (table[i] == NULL) {
			LOG_INF("entry %zu is NULL", i);
			return DC_EINVAL;
		}
		if (check_topic(table[i]) != DC_OK)
			return DC_EINVAL;
		for (size_t j = 0; j < i; j++) {
			if (strcmp(table[j]->name, table[i]->name) == 0)
				return bad(table[i], "two topics have the same name");
		}
	}
	return DC_OK;
}

/* ---------------------------------------------------------------- setup */

/* Undo dc_init() for the first count topics: a failed dc_init() has set up only those */
static void free_runtime(const struct dc_topic *const *table, size_t count)
{
	for (size_t i = 0; i < count; i++) {
		osal_free(*table[i]->rt);
		*table[i]->rt = NULL;
	}
}

int dc_init(const struct dc_topic *const *table, size_t count)
{
	if (s_table != NULL || dc_table_check(table, count) != DC_OK)
		return DC_EINVAL;

	for (size_t i = 0; i < count; i++) {
		const struct dc_topic *t = table[i];
		size_t buf = t->kind == DC_STATE ? t->size : 0;
		/* One allocation: the runtime, then a state's latest value, aligned for any type */
		struct dc_topic_rt *rt = osal_malloc(DC_ALIGN_UP(sizeof(*rt)) + buf);

		if (rt == NULL) {
			free_runtime(table, i);
			return DC_ENOMEM;
		}
		memset(rt, 0, sizeof(*rt));
		if (buf)
			rt->buf = (uint8_t *)rt + DC_ALIGN_UP(sizeof(*rt));
		*t->rt = rt;
		if ((t->kind == DC_STATE || t->kind == DC_EVENT) && t->size > s_max_payload)
			s_max_payload = t->size;
	}

	/* The smallest power of two from 8 up that keeps the index at most half full */
	for (s_index_size = 8; s_index_size < count * 2; s_index_size *= 2)
		;
	s_index = osal_malloc(s_index_size * sizeof(*s_index));
	if (s_index == NULL) {
		free_runtime(table, count);
		return DC_ENOMEM;
	}
	memset(s_index, 0, s_index_size * sizeof(*s_index));
	for (size_t i = 0; i < count; i++) {
		size_t slot = name_hash(table[i]->name) & (s_index_size - 1);

		/* Linear probing; never endless, as the index is at most half full */
		while (s_index[slot] != NULL)
			slot = (slot + 1) & (s_index_size - 1);
		s_index[slot] = table[i];
	}

	s_count = count;
	s_table = table;
	return DC_OK;
}

const struct dc_topic *dc_topic_find(const char *name)
{
	size_t slot;

	if (s_table == NULL || name == NULL)
		return NULL;

	slot = name_hash(name) & (s_index_size - 1);
	while (s_index[slot] != NULL) {
		if (strcmp(s_index[slot]->name, name) == 0)
			return s_index[slot];
		slot = (slot + 1) & (s_index_size - 1);
	}
	return NULL;
}

/* ---------------------------------------------------------------- state and events */

/* Lock held: queue a copy of an event for one subscriber, dropping its oldest when full */
static void queue_event(struct dc_sub *s, const void *data)
{
	const struct dc_topic *t = s->t;
	uint16_t tail;

	if (s->count == t->queue_len) {
		s->head = (uint16_t)((s->head + 1) % t->queue_len);
		s->count--;
		s->dropped++;
	}
	tail = (uint16_t)((s->head + s->count) % t->queue_len);
	memcpy(s->ring + (size_t)tail * t->size, data, t->size);
	s->count++;
}

int dc_publish(const struct dc_topic *t, const void *data, size_t size)
{
	struct dc_exec *kick = NULL;
	struct dc_topic_rt *rt;
	osal_irq_state_t irq;

	if (t == NULL || data == NULL || !dc_ready() || size != t->size ||
	    (t->kind != DC_STATE && t->kind != DC_EVENT))
		return DC_EINVAL;

	rt = dc_rt(t);
	irq = osal_irq_lock();
	rt->count++;
	if (t->kind == DC_STATE) {
		memcpy(rt->buf, data, size);
		rt->has_value = true;
	}
	for (struct dc_sub *s = rt->subs; s != NULL; s = s->next) {
		if (t->kind == DC_EVENT)
			queue_event(s, data);
		/* A state subscriber already queued will read the new value when it runs */
		if (!s->job.queued)
			dc_job_push(s->ex, &s->job, &kick);
	}
	osal_irq_unlock(irq);
	dc_kick(kick);
	return DC_OK;
}

bool dc_has_value(const struct dc_topic *t)
{
	/* Set once and never cleared, a byte: no lock */
	return t != NULL && dc_ready() && t->kind == DC_STATE && *t->rt != NULL &&
	       dc_rt(t)->has_value;
}

int dc_read(const struct dc_topic *t, void *buf, size_t size)
{
	struct dc_topic_rt *rt;
	osal_irq_state_t irq;
	int rc = DC_OK;

	if (t == NULL || buf == NULL || !dc_ready() || size != t->size || t->kind != DC_STATE)
		return DC_EINVAL;

	rt = dc_rt(t);
	irq = osal_irq_lock();
	if (rt->has_value)
		memcpy(buf, rt->buf, size);
	else
		rc = DC_ENODATA;
	osal_irq_unlock(irq);
	return rc;
}
