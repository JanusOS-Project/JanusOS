// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The diary's records as the usage service stores them. An hour comes after the events written
 * before it ended, and its rows come after it, with names instead of ids: the ids are this
 * session's. A record of another version is not read.
 */
#ifdef CONFIG_JANUS_USAGE
#include "usage_core.h"
#include "osal/irq.h"

#include <stddef.h>
#include <string.h>

/* Of every record's layout. Raise it with any change to one, enum usage_col included. */
#define FORMAT 1

enum record_type {
	RECORD_HOUR = 1,
	RECORD_APPS,
	RECORD_THREADS,
	RECORD_WAKERS,
	RECORD_EVENT,
};

struct head {
	uint8_t type, format;
	/* Of the whole record */
	uint16_t len;
};

/* Followed by the name of the version that ran */
struct hour_record {
	struct head head;
	struct usage_hour hour;
	/* What its run columns are the rates of */
	uint32_t hz[USAGE_RATES];
};

/* Followed by its rows, each with its name */
struct rows_record {
	struct head head;
	/* The hour before it, which it belongs to */
	uint32_t utc, span_ms;
	uint32_t count;
};

/* Followed by the name of what was in front, for that kind of event */
struct event_record {
	struct head head;
	struct usage_event event;
};

_Static_assert(sizeof(struct hour_record) + USAGE_NAME_SIZE <= USAGE_RECORD_MAX,
	       "an hour is one record");

/* What an hour's export goes through */
enum stage {
	STAGE_HOUR,
	STAGE_APPS,
	STAGE_THREADS,
	STAGE_WAKERS,
};

/* A row of any of the tables */
union row {
	struct usage_app app;
	struct usage_thread thread;
	struct usage_waker waker;
};

/* The tables, by their stage: the record and the size of a row, and where its name's id is */
static const struct {
	uint8_t record, size, id;
} tables[] = {
	[STAGE_APPS] = { RECORD_APPS, sizeof(struct usage_app), offsetof(struct usage_app, id) },
	[STAGE_THREADS] = { RECORD_THREADS, sizeof(struct usage_thread),
			    offsetof(struct usage_thread, id) },
	[STAGE_WAKERS] = { RECORD_WAKERS, sizeof(struct usage_waker),
			   offsetof(struct usage_waker, id) },
};

/* The rows an hour has in a stage's table */
static uint8_t *row_count(struct usage_slot *slot, unsigned stage)
{
	return stage == STAGE_APPS    ? &slot->app_count :
	       stage == STAGE_THREADS ? &slot->thread_count :
					&slot->waker_count;
}

static int get_row(uint32_t hour, const struct usage_slot *slot, unsigned stage, unsigned i,
		   union row *row)
{
	return stage == STAGE_APPS    ? usage_get_app(hour, slot, i, &row->app) :
	       stage == STAGE_THREADS ? usage_get_thread(hour, slot, i, &row->thread) :
					usage_get_waker(hour, slot, i, &row->waker);
}

/* What is left to read of a record */
struct bytes {
	const uint8_t *at;
	size_t left;
};

static bool take(struct bytes *from, void *to, size_t len)
{
	if (len > from->left)
		return false;
	memcpy(to, from->at, len);
	from->at += len;
	from->left -= len;
	return true;
}

/* Append a name with its length to a record, len bytes long; false when it does not fit */
static bool give_name(uint8_t *buf, size_t *len, uint8_t id)
{
	const char *name = usage_name(id);
	uint8_t size = strlen(name);

	if (*len + 1 + size > USAGE_RECORD_MAX)
		return false;
	buf[(*len)++] = size;
	memcpy(buf + *len, name, size);
	*len += size;
	return true;
}

/* The name in the bytes, as this session's id */
static bool take_name(struct bytes *from, enum usage_name_kind kind, uint8_t *id)
{
	char name[USAGE_NAME_SIZE];
	osal_irq_state_t lock;
	uint8_t len;

	if (!take(from, &len, 1) || len >= sizeof(name) || !take(from, name, len))
		return false;
	name[len] = '\0';
	lock = osal_irq_lock();
	/* What had no room for its name then has none now */
	*id = strcmp(name, usage_name(USAGE_OTHER)) ? usage_name_id(kind, name) : USAGE_OTHER;
	if (*id == USAGE_OTHER)
		usage.overflow[kind] = true;
	osal_irq_unlock(lock);
	return true;
}

/* Each of these writes one record, or none when nothing is left of its kind */

static size_t export_hour(const struct usage_slot *slot, uint8_t *buf)
{
	struct hour_record record = {
		.head = { RECORD_HOUR, FORMAT, 0 },
		.hour = slot->hour,
	};

	size_t used = sizeof(record);

	memcpy(record.hz, usage.hz, sizeof(record.hz));
	give_name(buf, &used, record.hour.v[COL_BUILD]);
	record.head.len = used;
	memcpy(buf, &record, sizeof(record));
	return used;
}

static size_t export_rows(struct usage_cursor *cursor, struct usage_slot *slot, uint8_t *buf)
{
	unsigned count = *row_count(slot, cursor->stage);
	struct rows_record record = {
		.head = { tables[cursor->stage].record, FORMAT, 0 },
		.utc = slot->hour.utc,
		.span_ms = slot->hour.v[COL_SPAN_MS],
	};
	size_t size = tables[cursor->stage].size;
	size_t used = sizeof(record), end;
	union row row;

	for (; cursor->row < count; cursor->row++) {
		/* Rows that later hours have overwritten are skipped */
		if (get_row(cursor->hour, slot, cursor->stage, cursor->row, &row) <= 0)
			continue;
		end = used + size;
		if (end > USAGE_RECORD_MAX ||
		    !give_name(buf, &end, ((uint8_t *)&row)[tables[cursor->stage].id]))
			break;
		memcpy(buf + used, &row, size);
		used = end;
		record.count++;
	}
	if (!record.count)
		return 0;
	record.head.len = used;
	memcpy(buf, &record, sizeof(record));
	return used;
}

static size_t export_event(uint32_t n, uint8_t *buf)
{
	struct event_record record = { .head = { RECORD_EVENT, FORMAT, 0 } };
	size_t used = sizeof(record);

	if (!usage_get_event(n, &record.event))
		return 0;
	if (record.event.kind == EVENT_FRONT)
		give_name(buf, &used, record.event.detail);
	record.head.len = used;
	memcpy(buf, &record, sizeof(record));
	return used;
}

/* Past a table whose rows are all out, to the next one with any or to the next hour */
static void advance(struct usage_cursor *cursor, struct usage_slot *slot)
{
	while (cursor->stage <= STAGE_WAKERS && cursor->row >= *row_count(slot, cursor->stage)) {
		cursor->stage++;
		cursor->row = 0;
	}
	if (cursor->stage > STAGE_WAKERS)
		*cursor = (struct usage_cursor){ .event = cursor->event, .hour = cursor->hour + 1 };
}

/* The record at the cursor, which moves past it; 0 when there is none left */
static size_t export_next(struct usage_cursor *cursor, uint8_t *buf)
{
	struct usage_slot slot;
	uint32_t hours, events, first;
	osal_irq_state_t lock;
	size_t len;

	for (;;) {
		lock = osal_irq_lock();
		hours = usage.hour_end;
		events = usage.event_end;
		osal_irq_unlock(lock);

		/* What was overwritten before it could be stored is lost */
		first = usage_first(hours, CONFIG_JANUS_USAGE_HOURS);
		if (cursor->hour < first)
			*cursor = (struct usage_cursor){ .event = cursor->event, .hour = first };
		first = usage_first(events, CONFIG_JANUS_USAGE_EVENTS);
		if (cursor->event < first)
			cursor->event = first;

		if (cursor->hour < hours) {
			if (!usage_get_hour(cursor->hour, &slot))
				continue;
			events = slot.events;
		}
		if (cursor->stage == STAGE_HOUR && cursor->event < events) {
			len = export_event(cursor->event++, buf);
		} else if (cursor->hour == hours) {
			return 0;
		} else if (cursor->stage == STAGE_HOUR) {
			len = export_hour(&slot, buf);
			cursor->stage = STAGE_APPS;
			advance(cursor, &slot);
		} else {
			len = export_rows(cursor, &slot, buf);
			advance(cursor, &slot);
		}
		if (len)
			return len;
	}
}

size_t usage_export(void *buf, size_t size)
{
	struct usage_cursor cursor = usage.stored;
	uint8_t *out = buf;
	size_t used = 0, len = 1;

	/* Each is written in place, so there has to be room for any */
	while (len && size - used >= USAGE_RECORD_MAX) {
		len = export_next(&cursor, out + used);
		used += len;
	}
	usage.exported = cursor;
	return used;
}

void usage_stored(void)
{
	usage.stored = usage.exported;
}

void usage_failed(void)
{
	usage.errors++;
}

/* Each of these takes in the whole record, or tells that it is not one */

static bool import_hour(struct bytes *from)
{
	struct hour_record record;
	uint32_t run[USAGE_RATES];
	osal_irq_state_t lock;
	uint8_t build;

	if (!take(from, &record, sizeof(record)) || !take_name(from, USAGE_BUILD, &build))
		return false;
	record.hour.v[COL_BUILD] = build;
	memcpy(run, &record.hour.v[COL_RUN_MS], sizeof(run));
	memset(&record.hour.v[COL_RUN_MS], 0, sizeof(run));
	lock = osal_irq_lock();
	for (unsigned i = 0; i < USAGE_RATES; i++) {
		if (run[i])
			record.hour.v[COL_RUN_MS + usage_rate_id(record.hz[i])] += run[i];
	}
	usage_put_hour(&record.hour, usage_marks());
	osal_irq_unlock(lock);
	return true;
}

static bool import_rows(struct bytes *from, enum stage stage)
{
	struct usage_slot *slot = NULL;
	enum usage_name_kind kind;
	struct rows_record record;
	osal_irq_state_t lock;
	union row row;
	uint8_t *count;

	if (!take(from, &record, sizeof(record)))
		return false;
	if (usage.hour_end)
		slot = &usage.hours[(usage.hour_end - 1) % CONFIG_JANUS_USAGE_HOURS];
	/* The rows of an hour that is not there are of no use */
	if (!slot || slot->hour.utc != record.utc || slot->hour.v[COL_SPAN_MS] != record.span_ms)
		return true;
	count = row_count(slot, stage);
	while (record.count--) {
		if (!take(from, &row, tables[stage].size))
			return false;
		kind = stage == STAGE_APPS    ? USAGE_APP :
		       stage == STAGE_THREADS ? USAGE_THREAD :
						row.waker.kind;
		if (kind >= USAGE_NAME_KINDS ||
		    !take_name(from, kind, (uint8_t *)&row + tables[stage].id))
			return false;
		lock = osal_irq_lock();
		if (*count < UINT8_MAX) {
			if (stage == STAGE_APPS)
				usage_put_app(&row.app);
			else if (stage == STAGE_THREADS)
				usage_put_thread(&row.thread);
			else
				usage_put_waker(&row.waker);
			(*count)++;
		}
		osal_irq_unlock(lock);
	}
	return true;
}

static bool import_event(struct bytes *from)
{
	struct event_record record;
	osal_irq_state_t lock;
	uint8_t id;

	if (!take(from, &record, sizeof(record)) || record.event.kind >= USAGE_EVENT_KINDS)
		return false;
	if (record.event.kind == EVENT_FRONT) {
		if (!take_name(from, USAGE_APP, &id))
			return false;
		record.event.detail = id;
	}
	lock = osal_irq_lock();
	usage_put_event(&record.event);
	osal_irq_unlock(lock);
	return true;
}

size_t usage_import(const void *buf, size_t len)
{
	const uint8_t *in = buf;
	size_t taken = 0;
	struct bytes record;
	struct head head;
	bool ok = !usage.restored;

	while (ok && len - taken >= sizeof(head)) {
		memcpy(&head, in + taken, sizeof(head));
		if (head.format != FORMAT || head.len < sizeof(head) || head.len > len - taken)
			break;
		record = (struct bytes){ in + taken, head.len };
		switch (head.type) {
		case RECORD_HOUR:
			ok = import_hour(&record);
			break;
		case RECORD_APPS:
			ok = import_rows(&record, STAGE_APPS);
			break;
		case RECORD_THREADS:
			ok = import_rows(&record, STAGE_THREADS);
			break;
		case RECORD_WAKERS:
			ok = import_rows(&record, STAGE_WAKERS);
			break;
		case RECORD_EVENT:
			ok = import_event(&record);
			break;
		default:
			ok = false;
		}
		if (ok)
			taken += head.len;
	}
	return taken;
}

void usage_restored(void)
{
	osal_irq_state_t lock = osal_irq_lock();

	if (!usage.restored) {
		usage.restored = true;
		/* What came from the store need not go back there */
		usage.stored =
			(struct usage_cursor){ .event = usage.event_end, .hour = usage.hour_end };
		usage.exported = usage.stored;
		if (usage.clocked)
			usage_put_aside();
	}
	osal_irq_unlock(lock);
}
#endif
