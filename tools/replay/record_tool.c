// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * A recording written on the host by the watch's own packing and window (trace/record.c,
 * services/record/window.c), for the tests of what reads one (tools/webota/src/motion-record.js):
 * so they check the format, not a second idea of it. Built by tools/webota/src/replay-host.js.
 *
 *   record_tool < INPUT > RECORDING
 *
 * INPUT has a line for each thing told:
 *
 *   batch JOIN MS X Y Z ...   samples in mg, JOIN as enum record_join
 *   mark KIND MS HEX          HEX "-" for no data
 *   stop                      the session ends by a command
 *   cut                       the watch starts anew: the page begun is lost
 *
 * A session begins with the first line and with each after "stop" or "cut".
 */
#include "record/window.h"
#include "trace/record.h"

#include "osal/irq.h"
#include "osal/time.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static struct record_page flash[RECORD_BLOCKS][RECORD_BLOCK_PAGES];
static bool written[RECORD_BLOCKS][RECORD_BLOCK_PAGES];
static struct window window;

osal_irq_state_t osal_irq_lock(void)
{
	return 0;
}

void osal_irq_unlock(osal_irq_state_t state)
{
	(void)state;
}

uint32_t osal_time_ms(void)
{
	return 0;
}

int record_hw_bad(uint32_t block)
{
	(void)block;
	return 0;
}

int record_hw_read(uint32_t block, uint32_t page, struct record_page *to)
{
	*to = flash[block - RECORD_WINDOW][page];
	return written[block - RECORD_WINDOW][page];
}

int record_hw_write(uint32_t block, uint32_t page, const struct record_page *from)
{
	if (written[block - RECORD_WINDOW][page])
		return -EINVAL;
	flash[block - RECORD_WINDOW][page] = *from;
	written[block - RECORD_WINDOW][page] = true;
	return 0;
}

int record_hw_erase(uint32_t block)
{
	memset(flash[block - RECORD_WINDOW], 0xff, sizeof(flash[0]));
	memset(written[block - RECORD_WINDOW], 0, sizeof(written[0]));
	return 0;
}

uint32_t record_hw_us(void)
{
	return 0;
}

uint32_t record_hw_crc(uint32_t crc, const void *data, size_t size)
{
	const uint8_t *at = data;

	for (crc = ~crc; size--; at++) {
		crc ^= *at;
		for (int bit = 0; bit < 8; bit++)
			crc = crc & 1 ? crc >> 1 ^ 0xedb88320U : crc >> 1;
	}
	return ~crc;
}

static void die(const char *what, unsigned long line)
{
	fprintf(stderr, "record_tool: line %lu: %s\n", line, what);
	exit(1);
}

static uint32_t session;
static bool first;

static void begin(void)
{
	/* As after a start: it finds its place by what is there */
	if (window_scan(&window))
		die("the window does not read", 0);
	session = window.session + 1;
	first = true;
	record_begin(false, NULL);
}

static void store(bool ended, unsigned long line)
{
	struct record_page *page;

	while ((page = record_oldest(true)) != NULL) {
		struct record_counts counts;
		uint8_t flags = first ? RECORD_FIRST : 0;

		record_counts(&counts);
		if (ended && counts.end - counts.first == 1)
			flags |= RECORD_ENDED;
		if (window_append(&window, page, session, flags))
			die("no room", line);
		first = false;
		record_stored();
	}
}

static void batch(char *text, unsigned long line)
{
	static int16_t mg[256][3];
	char *at = text, *end;
	unsigned long join = strtoul(at, &at, 10), ms = strtoul(at, &at, 10);
	unsigned count = 0;

	for (long value = strtol(at, &end, 10); end != at; value = strtol(at, &end, 10)) {
		if (count == sizeof(mg) / sizeof(mg[0][0]) || value != (int16_t)value)
			die("not a sample", line);
		mg[count / 3][count % 3] = (int16_t)value;
		count++;
		at = end;
	}
	if (!count || count % 3)
		die("not whole samples", line);
	record_motion(mg[0], count / 3, (uint32_t)ms, (enum record_join)join);
}

static void mark(const char *text, unsigned long line)
{
	uint8_t data[RECORD_MARK_MAX];
	unsigned kind, ms, size = 0, byte;
	int at = 0;

	if (sscanf(text, "%u %u %n", &kind, &ms, &at) != 2 || !at)
		die("not a mark", line);
	for (; size < sizeof(data) && sscanf(text + at, "%2x", &byte) == 1; at += 2)
		data[size++] = (uint8_t)byte;
	record_mark((enum record_mark)kind, ms, data, size);
}

int main(void)
{
	static char text[8192];
	unsigned long line = 0;
	uint32_t blocks = 0;
	bool on = false;

	memset(flash, 0xff, sizeof(flash));
	while (fgets(text, sizeof(text), stdin)) {
		line++;
		if (!on)
			begin();
		on = true;
		if (!strncmp(text, "batch ", 6)) {
			batch(text + 6, line);
		} else if (!strncmp(text, "mark ", 5)) {
			mark(text + 5, line);
		} else if (!strcmp(text, "stop\n")) {
			record_end();
			store(true, line);
			on = false;
		} else if (!strcmp(text, "cut\n")) {
			on = false;
		} else {
			die("not understood", line);
		}
		if (on)
			store(false, line);
	}
	for (uint32_t block = 0; block < RECORD_BLOCKS; block++) {
		if (written[block][0])
			blocks = block + 1;
	}
	if (ferror(stdin) || fwrite(flash, sizeof(flash[0]), blocks, stdout) != blocks ||
	    fflush(stdout))
		die("cannot read or write", line);
	return 0;
}
