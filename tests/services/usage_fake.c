// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The stand-in for the power diary, see usage_fake.h. The linker gives the service these functions
 * for the diary's own (--wrap), so the diary may be linked too, for the recorder that counts in it.
 */
#include "usage_fake.h"

#include "harness.h"

#include "trace/usage.h"

#include <string.h>

void __wrap_usage_clock(uint32_t utc, int offset_min, uint32_t began_ms);
void __wrap_usage_close(void);
size_t __wrap_usage_export(void *buf, size_t size);
void __wrap_usage_stored(void);
void __wrap_usage_failed(void);
size_t __wrap_usage_import(const void *buf, size_t len);
void __wrap_usage_restored(void);

#define MARK 0x55aa1234u

struct usage_fake usage_fake = { .per_hour = 1 };

/* What the last export gave last, until usage_stored() */
static uint32_t s_exported;

static void check_thread(void)
{
	/* usage_restored() may come from services_start(), where only one thread runs */
	if (!on_thread("system"))
		usage_fake.broken++;
}

static void end_hour(void)
{
	usage_fake.made += usage_fake.per_hour;
}

void __wrap_usage_clock(uint32_t utc, int offset_min, uint32_t began_ms)
{
	check_thread();
	if (usage_fake.restores && usage_fake.clocks && utc / 3600 != usage_fake.utc / 3600) {
		usage_fake.hours++;
		end_hour();
	}
	usage_fake.utc = utc;
	usage_fake.offset_min = offset_min;
	usage_fake.began_ms = began_ms;
	usage_fake.clocks++;
}

void __wrap_usage_close(void)
{
	check_thread();
	usage_fake.closes++;
	end_hour();
}

size_t __wrap_usage_export(void *buf, size_t size)
{
	uint8_t *p = buf;
	uint32_t n = usage_fake.stored, head[2];
	size_t len = 0;

	check_thread();
	if (size < USAGE_RECORD_MAX || !usage_fake.restores)
		usage_fake.broken++;
	while (n < usage_fake.made && len + USAGE_FAKE_RECORD <= size) {
		n++;
		head[0] = MARK;
		head[1] = n;
		memset(p + len, (int)n, USAGE_FAKE_RECORD);
		memcpy(p + len, head, sizeof(head));
		len += USAGE_FAKE_RECORD;
	}
	s_exported = n;
	if (len != 0)
		usage_fake.exports++;
	return len;
}

void __wrap_usage_stored(void)
{
	check_thread();
	if (s_exported == usage_fake.stored)
		usage_fake.broken++;
	usage_fake.stored = s_exported;
}

void __wrap_usage_failed(void)
{
	check_thread();
	usage_fake.failures++;
}

size_t __wrap_usage_import(const void *buf, size_t len)
{
	const uint8_t *p = buf;
	uint32_t head[2];
	size_t at;

	check_thread();
	if (usage_fake.restores)
		usage_fake.broken++;
	for (at = 0; at + USAGE_FAKE_RECORD <= len; at += USAGE_FAKE_RECORD) {
		memcpy(head, p + at, sizeof(head));
		if (head[0] != MARK) {
			usage_fake.foreign++;
			return at;
		}
		if (usage_fake.imported == 0)
			usage_fake.first = head[1];
		else if (head[1] != usage_fake.last + 1)
			usage_fake.broken++;
		usage_fake.last = head[1];
		usage_fake.imported++;
	}
	/* As the diary, which goes on where the last session was */
	usage_fake.made = usage_fake.stored = usage_fake.last;
	return at;
}

void __wrap_usage_restored(void)
{
	usage_fake.restores++;
}
