/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * A stand-in for the power diary (trace/usage.h) behind the usage service: it ends an hour as the
 * diary does and notes what it is told, but its records are only numbers, 1, 2, 3 and so on.
 */
#ifndef TESTS_SERVICES_USAGE_FAKE_H
#define TESTS_SERVICES_USAGE_FAKE_H

#include <stdbool.h>
#include <stdint.h>

/* The size of a record: some twenty go into one block of the log */
#define USAGE_FAKE_RECORD 200

struct usage_fake {
	/* The last usage_clock(), and how many there were */
	uint32_t utc, began_ms, clocks;
	int offset_min;
	/* How many records an hour that ends makes, 1 unless a test says so */
	uint32_t per_hour;
	/* The last record made, and the last one stored: those between are to be stored */
	uint32_t made, stored;
	/* Calls: hours ended by the clock, usage_close(), exports with something, failures */
	uint32_t hours, closes, exports, failures;
	/* Records imported: how many, the first and the last; and records that were none */
	uint32_t imported, first, last, foreign;
	/* usage_restored() was called; how often; and what had been imported by then */
	uint32_t restores;
	/*
	 * A rule of trace/usage.h broken: a call on another thread than the system work queue's,
	 * an import after usage_restored(), usage_stored() without an export, imports not in order
	 */
	uint32_t broken;
};

extern struct usage_fake usage_fake;

#endif /* TESTS_SERVICES_USAGE_FAKE_H */
