// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Advance only the recorder clock across a wrap and thirty days of reads.
 */
#include "trace/power.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t now = UINT32_MAX - 120000;
static char out[2048];
static int failures;

uint32_t __wrap_osal_time_ms(void);

uint32_t __wrap_osal_time_ms(void)
{
	return now;
}

static void contains(const char *query, const char *expected)
{
	if (pmon_report(query, out, sizeof(out)) <= 0 || !strstr(out, expected)) {
		printf("missing %s in %s\n", expected, out);
		failures++;
	}
}

int main(void)
{
	struct pmon_reading r = {
		.mv = 4300,
		.pct = 100,
		.raw_pct = 100,
		.quality = PMON_VOLTAGE | PMON_ONLINE | PMON_CHARGE | PMON_PLUGGED,
	};

	pmon_begin(1, 0, true);
	pmon_clock_begin(240000000, 0x0d0b, 8, true);
	pmon_latency(500);
	pmon_sample(&r);
	now += 20000;
	r.quality &= ~PMON_PLUGGED;
	pmon_sample(&r);
	contains("power clocks", "latency_us=500");
	contains("power clocks", "s0=11 s1=13 step=8 requested=1");
	pmon_rate(48000000, true);
	pmon_dark();
	for (unsigned i = 1; i <= 30 * 24 * 60; ++i) {
		now += 60000;
		r.mv = 4300 - i / 60;
		pmon_residency(PMON_DEEP, 59000000, 19);
		pmon_sample(&r);
	}
	pmon_rate(240000000, true);
	contains("power clocks", "background_ms=2592000000");
	pmon_load(610, true);
	pmon_load(94, false);
	contains("power rates", "hz=48000000 ms=2592000000");
	contains("power rates", "hz=240000000 ms=20000");
	contains("power rates", "load=94 samples=2 boosts=1 overflow=0");
	contains("power", "reads=43202 errors=0 mv=3580");
	contains("power", "samples=2882 ");
	contains("power samples 0", ",4300,100,100,0,15,");
	contains("power samples 1", ",4300,100,100,0,7,");
	contains("power samples 2881", ",3580,100,100,0,7,2592000000,0,0,0,2548800000000,43200\n");

	/* Live voltage changes independently. Both edges of a sensor
	 * error and a new charge state bypass the spacing limit. */
	r.mv = 3579;
	pmon_sample(&r);
	contains("power", "mv=3579");
	pmon_sample(NULL);
	pmon_sample(NULL);
	pmon_sample(&r);
	r.charge = 1;
	pmon_sample(&r);
	contains("power", "reads=43207 errors=2");
	contains("power", "samples=2885 ");
	contains("power samples 2884", ",3579,100,100,1,7,");
	printf("%d failure(s)\n", failures);
	exit(failures != 0);
}
