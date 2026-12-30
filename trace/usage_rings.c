// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The diary's names and its rings of finished hours, rows and events. Readers copy one entry at
 * a time, with interrupts locked, by its number since the first one; writers overtake them.
 */
#ifdef CONFIG_JANUS_USAGE
#include "usage_core.h"
#include "osal/irq.h"
#include "osal/time.h"

#include <errno.h>
#include <string.h>

/* As a name is kept: cut, and with nothing in it that ends a field or a line */
static void clean(char *text, const char *name)
{
	size_t len = 0;

	if (!name || !*name)
		name = "unnamed";
	for (; name[len] && len < USAGE_NAME_SIZE - 1; len++)
		text[len] = name[len] == ',' || (unsigned char)name[len] < ' ' ? '_' : name[len];
	text[len] = '\0';
}

uint8_t usage_name_id(enum usage_name_kind kind, const char *name)
{
	char text[USAGE_NAME_SIZE];
	unsigned id;

	clean(text, name);
	for (id = 0; id < CONFIG_JANUS_USAGE_NAMES && usage.names[id].text[0]; id++) {
		if (usage.names[id].kind == kind && !strcmp(usage.names[id].text, text))
			return id;
	}
	if (id == CONFIG_JANUS_USAGE_NAMES) {
		usage.overflow[kind] = true;
		return USAGE_OTHER;
	}
	memcpy(usage.names[id].text, text, sizeof(text));
	usage.names[id].kind = kind;
	return id;
}

bool usage_name_is(uint8_t id, const char *name)
{
	char text[USAGE_NAME_SIZE];

	if (id >= CONFIG_JANUS_USAGE_NAMES)
		return true;
	clean(text, name);
	return !strcmp(usage.names[id].text, text);
}

const char *usage_name(uint8_t id)
{
	return id < CONFIG_JANUS_USAGE_NAMES ? usage.names[id].text : "other";
}

struct usage_marks usage_marks(void)
{
	return (struct usage_marks){ usage.app_end, usage.thread_end, usage.waker_end };
}

void usage_put_hour(const struct usage_hour *hour, struct usage_marks from)
{
	usage.hours[usage.hour_end++ % CONFIG_JANUS_USAGE_HOURS] = (struct usage_slot){
		.hour = *hour,
		.apps = from.apps,
		.threads = from.threads,
		.wakers = from.wakers,
		.events = usage.event_end,
		.app_count = usage.app_end - from.apps,
		.thread_count = usage.thread_end - from.threads,
		.waker_count = usage.waker_end - from.wakers,
	};
}

void usage_put_app(const struct usage_app *row)
{
	usage.apps[usage.app_end++ % CONFIG_JANUS_USAGE_ROWS] = *row;
}

void usage_put_thread(const struct usage_thread *row)
{
	usage.threads[usage.thread_end++ % CONFIG_JANUS_USAGE_ROWS] = *row;
}

void usage_put_waker(const struct usage_waker *row)
{
	usage.wakers[usage.waker_end++ % CONFIG_JANUS_USAGE_ROWS] = *row;
}

void usage_put_event(const struct usage_event *event)
{
	usage.events[usage.event_end++ % CONFIG_JANUS_USAGE_EVENTS] = *event;
}

/* Lock interrupts at a moment when no hour is on its way into the rings */
static osal_irq_state_t lock_closed(void)
{
	osal_irq_state_t lock = osal_irq_lock();

	while (usage.closing) {
		osal_irq_unlock(lock);
		osal_sleep_ms(1);
		lock = osal_irq_lock();
	}
	return lock;
}

bool usage_get_hour(uint32_t n, struct usage_slot *slot)
{
	osal_irq_state_t lock = lock_closed();
	bool ok = true;

	if (n == usage.hour_end) {
		usage_settle();
		*slot = (struct usage_slot){
			.events = usage.event_end,
			.app_count = USAGE_IDS,
			.thread_count = USAGE_IDS,
			.waker_count = USAGE_IDS,
		};
		usage_part_hour(&usage.part[usage.open], &slot->hour);
		slot->hour.flags |= USAGE_OPEN;
	} else if (n < usage.hour_end &&
		   n >= usage_first(usage.hour_end, CONFIG_JANUS_USAGE_HOURS)) {
		*slot = usage.hours[n % CONFIG_JANUS_USAGE_HOURS];
	} else {
		ok = false;
	}
	osal_irq_unlock(lock);
	return ok;
}

/* Whether the hour under way is still n */
static bool still_open(uint32_t n)
{
	return usage.hour_end == n && !usage.closing;
}

int usage_get_app(uint32_t n, const struct usage_slot *slot, unsigned i, struct usage_app *row)
{
	uint32_t seq = slot->apps + i;
	osal_irq_state_t lock = osal_irq_lock();
	int rc = 1;

	if (slot->hour.flags & USAGE_OPEN)
		rc = still_open(n) ? usage_part_app(&usage.part[usage.open], i, row) : -EAGAIN;
	else if (seq < usage_first(usage.app_end, CONFIG_JANUS_USAGE_ROWS))
		rc = -ERANGE;
	else
		*row = usage.apps[seq % CONFIG_JANUS_USAGE_ROWS];
	osal_irq_unlock(lock);
	return rc;
}

int usage_get_thread(uint32_t n, const struct usage_slot *slot, unsigned i,
		     struct usage_thread *row)
{
	uint32_t seq = slot->threads + i;
	osal_irq_state_t lock = osal_irq_lock();
	int rc = 1;

	if (slot->hour.flags & USAGE_OPEN)
		rc = still_open(n) ? usage_part_thread(&usage.part[usage.open], i, row) : -EAGAIN;
	else if (seq < usage_first(usage.thread_end, CONFIG_JANUS_USAGE_ROWS))
		rc = -ERANGE;
	else
		*row = usage.threads[seq % CONFIG_JANUS_USAGE_ROWS];
	osal_irq_unlock(lock);
	return rc;
}

int usage_get_waker(uint32_t n, const struct usage_slot *slot, unsigned i, struct usage_waker *row)
{
	uint32_t seq = slot->wakers + i;
	osal_irq_state_t lock = osal_irq_lock();
	int rc = 1;

	if (slot->hour.flags & USAGE_OPEN)
		rc = still_open(n) ? usage_part_waker(&usage.part[usage.open], i, row) : -EAGAIN;
	else if (seq < usage_first(usage.waker_end, CONFIG_JANUS_USAGE_ROWS))
		rc = -ERANGE;
	else
		*row = usage.wakers[seq % CONFIG_JANUS_USAGE_ROWS];
	osal_irq_unlock(lock);
	return rc;
}

bool usage_get_event(uint32_t n, struct usage_event *event)
{
	osal_irq_state_t lock = osal_irq_lock();
	bool ok = n < usage.event_end &&
		  n >= usage_first(usage.event_end, CONFIG_JANUS_USAGE_EVENTS);

	if (ok)
		*event = usage.events[n % CONFIG_JANUS_USAGE_EVENTS];
	osal_irq_unlock(lock);
	return ok;
}
#endif
