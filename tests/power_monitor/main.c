// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The same recorder with either option alone and with both enabled.
 */
#include "trace/power.h"
#include "trace/idle.h"
#include "osal/osal.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char out[2048];
static int failures;

static void check(bool ok, int line)
{
	if (!ok) {
		printf("power monitor failed at line %d\n", line);
		failures++;
	}
}

#define CHECK(x) check((x), __LINE__)

#ifdef CONFIG_JANUS_POWER_TRACE
static unsigned event_count(void)
{
	const char *value;

	CHECK(pmon_report("power", out, sizeof(out)) > 0);
	value = strstr(out, " events=");
	CHECK(value);
	return value ? strtoul(value + strlen(" events="), NULL, 10) : 0;
}

static void wake_trace(void)
{
	char cmd[40];
	unsigned first = event_count();

	/* No speculative press while visible. A motion trigger alone does
	 * not select the source or start display latency accounting. */
	pmon_trigger(PMON_CROWN);
	pmon_trigger(PMON_WRIST);
	pmon_dark();
	CHECK(event_count() == first + 1);
	first++;
	pmon_trigger(PMON_TOUCH);
	pmon_trigger(PMON_WRIST);
	pmon_gesture(PMON_RAISED, UINT32_MAX - 3);
	osal_sleep_ms(2);
	pmon_press(PMON_WRIST);
	pmon_trigger(PMON_LOWER);
	osal_sleep_ms(3);
	pmon_visible();
	CHECK(event_count() == first + 4);
	snprintf(cmd, sizeof(cmd), "power events %u", first);
	CHECK(pmon_report(cmd, out, sizeof(out)) > 0);
	CHECK(strstr(out, ",motion,4\n") && strstr(out, ",raise,4294967292\n"));
	CHECK(strstr(out, ",key,4\n") && strstr(out, ",visible,3\n"));

	first = event_count();
	pmon_gesture(PMON_LOWERED, 14);
	pmon_gesture(PMON_CANCELLED, 14);
	pmon_dark();
	pmon_trigger(PMON_CROWN);
	CHECK(event_count() == first + 4);
	snprintf(cmd, sizeof(cmd), "power events %u", first);
	CHECK(pmon_report(cmd, out, sizeof(out)) > 0);
	CHECK(strstr(out, ",lower,14\n") && strstr(out, ",cancel,14\n"));
	CHECK(strstr(out, ",edge,1\n"));
	osal_sleep_ms(4);
	pmon_press(PMON_CROWN);
	osal_sleep_ms(1);
	pmon_visible();
	CHECK(pmon_report("power", out, sizeof(out)) > 0);
	CHECK(strstr(out, "last_ms=1 "));

	first = event_count();
	pmon_button(PMON_WRIST, true);
	pmon_button(PMON_CROWN, true);
	pmon_button(PMON_CROWN, false);
	CHECK(event_count() == first + 2);
	snprintf(cmd, sizeof(cmd), "power events %u", first);
	CHECK(pmon_report(cmd, out, sizeof(out)) > 0);
	CHECK(strstr(out, ",press,1\n") && strstr(out, ",release,1\n"));
}
#endif

static void runner(void *arg)
{
	struct pmon_reading r = { .mv = 3999, .pct = 81, .raw_pct = 78, .quality = PMON_VOLTAGE };
	int n;

	(void)arg;
	pmon_begin(7, 42, true);
	pmon_begin(8, 1, false);
	pmon_visible();
	pmon_press(PMON_CROWN);
	pmon_dark();
	pmon_dark();
	osal_sleep_ms(8);
	pmon_press(PMON_LOWER);
	osal_sleep_ms(3);
	pmon_press(PMON_CROWN);
	osal_sleep_ms(2);
	pmon_visible();
	pmon_visible();
	pmon_blocked(PMON_DEADLINE);
	pmon_blocked(PMON_BLOCKS);
#ifdef CONFIG_JANUS_POWER_STATS
	pmon_task(PMON_RTC);
	pmon_task(PMON_POLL);
	pmon_task(PMON_ALIGNED);
	pmon_task(PMON_CHARGER);
	pmon_task(PMON_TASKS);
	CHECK(pmon_report("power schedule", out, sizeof(out)) > 0);
	CHECK(!strcmp(out, "rtc=1 early=0 failed=0 poll=1 aligned=1 charger=1\n"));
#ifdef CONFIG_JANUS_WDT_STATS
	CHECK(pmon_report("power supervisor", out, sizeof(out)) > 0);
	CHECK(strstr(out, "checks=0 signals=0") != NULL);
#endif
	pmon_retention(true, true, PMON_SUPPLY_D1);
	pmon_retention(true, true, PMON_SUPPLY_D0);
	pmon_retention(true, false, PMON_SUPPLY_OTHER);
	pmon_retention(false, true, PMON_SUPPLY_D0);
	pmon_timer(9750000, false, true, 0, 998000);
	pmon_timer(9750000, false, false, 1, 1234);
	pmon_timer(9750000, false, false, 2, 65000);
	pmon_residency(PMON_IDLE, 3000000000U, 15);
	pmon_residency(PMON_IDLE, 3000000000U, 15);
	pmon_link(true, false);
	pmon_request(true, false);
	pmon_rejected();
	pmon_request(false, true);
	pmon_motion_batch(4, false, 80);
	pmon_motion_batch(10, false, 200);
	pmon_motion_batch(-EIO, true, 200);
	pmon_steps(31);
	pmon_motion_armed(true);
	pmon_motion_armed(true);
	CHECK(pmon_report("power motion", out, sizeof(out)) > 0);
	CHECK(strstr(out, "steps=31 frames=14 irq=2 timeout=1 errors=1 batch_ms=200 changes=1"));
	CHECK(strstr(out, "armed=1 parks=1 resumes=0"));
	pmon_motion_armed(false);
	CHECK(pmon_report("power motion", out, sizeof(out)) > 0);
	CHECK(strstr(out, "armed=0 parks=1 resumes=1"));

	pmon_interval(90000, 4, 400);
	pmon_packet(true, true);
	pmon_packet(false, true);
	pmon_link(true, true);
	pmon_residency(PMON_DEEP, 20000, 19);
	pmon_link(false, false);
	CHECK(pmon_report("power link", out, sizeof(out)) > 0);
	CHECK(strstr(out, "peers=1 up=0 allowed=0 grants=1") != NULL);
	CHECK(strstr(out, "slow=1 fast=1 rejected=2") != NULL);
	CHECK(strstr(out, "tx=1 rx=1 failed=0 deep_n=1 deep_us=20000") != NULL);
	CHECK(strstr(out, "retained_interval_us=90000") != NULL);
	CHECK(strstr(out, "unsafe=0") != NULL);
	pmon_residency(PMON_MODES, 500, 20);
	CHECK(pmon_report("power vectors", out, sizeof(out)) > 0);
	CHECK(!strcmp(out, "15,2\n19,1\n"));
#else
	CHECK(pmon_report("power vectors", out, sizeof(out)) == -EINVAL);
#endif
	pmon_sample(NULL);
	for (unsigned int i = 0; i < 5; i++) {
		pmon_sample(&r);
		r.mv--;
	}
	CHECK(pmon_report("power", out, sizeof(out)) > 0);
	CHECK(strstr(out, "session=7 reset=42 valid=1") != NULL);
	CHECK(strstr(out, "dark=0 dark_ms=13 blanks=1 crown=0 lower=1 unknown=0 last_ms=5") !=
	      NULL);
	CHECK(strstr(out, "blocked=0,0,0,0,1 reads=6 errors=1") != NULL);
	CHECK(strstr(out, "mv=3995 raw=78 pct=81 charge=0 quality=1") != NULL);
#ifdef CONFIG_JANUS_POWER_STATS
	CHECK(strstr(out, "verified=2 corrupt=1 fallback=1 d1=1 d0=1") != NULL);
	CHECK(strstr(out, "rate_mHz=9750000 lxt=0 expired=1 early=2 pins=1,1 longest_us=998000") !=
	      NULL);
	CHECK(strstr(out, "idle_us=6000000000 idle_n=2 deep_us=20000 deep_n=1") != NULL);
#endif
#ifdef CONFIG_JANUS_POWER_TRACE
	CHECK(strstr(out, "samples=6 events=5") != NULL);
	CHECK(pmon_report("power events 0", out, sizeof(out)) == -ERANGE);
	CHECK(pmon_report("power events 1", out, sizeof(out)) > 0);
	CHECK(strstr(out, ",off,1\n") && strstr(out, ",key,2\n") && strstr(out, ",visible,5\n"));
	CHECK(pmon_report("power samples 1", out, sizeof(out)) == -ERANGE);
	CHECK(pmon_report("power samples 2", out, sizeof(out)) > 0);
	CHECK(strstr(out, ",3998,78,81,0,1,13,1,") && strstr(out, ",3995,78,81,0,1,13,1,"));
	n = strchr(out, '\n') ? (int)(strchr(out, '\n') - out) + 1 : 0;
	CHECK(n > 0);
	CHECK(pmon_report("power samples 2", out, n + 1) == n);
	CHECK(pmon_report("power samples 6", out, sizeof(out)) == 0);
	CHECK(pmon_report("power samples 7", out, sizeof(out)) == -ERANGE);
	CHECK(pmon_report("power samples 0x", out, sizeof(out)) == -EINVAL);
	CHECK(pmon_report("power events 4294967296", out, sizeof(out)) == -EINVAL);
#else
	n = pmon_report("power samples 0", out, sizeof(out));
	CHECK(n == -EINVAL);
#endif
#ifdef CONFIG_JANUS_POWER_STATS
	pmon_choice(PMON_PREDICTED, 160000, 71000, 80000, 1);
	pmon_outcome(false, 0, 76000);
	pmon_choice(PMON_RETAIN, 60000000, 60000000, 80000, 0);
	pmon_outcome(false, 3400, 300);
	pmon_choice(PMON_RETAIN, 60000000, 60000000, 80000, 0);
	pmon_outcome(true, 4800, 70000);
	pmon_choice(PMON_REASONS, 1, 1, 1, 1);
	CHECK(pmon_report("power policy", out, sizeof(out)) > 0);
	CHECK(strstr(out, "forecast=1 request=2 predicted=1") != NULL);
	CHECK(strstr(out, "returns=3 last_us=70000 aborted=1 short=1") != NULL);
	CHECK(strstr(out, "handoff_us=4800 rejected_us=3400 retained_us=70000") != NULL);
	CHECK(pmon_report("power policy", out, 4) == -ENOSPC);
	pmon_radio(false, false, false, false);
	pmon_radio(true, false, true, true);
	pmon_load(111, true);
	CHECK(pmon_report("power rates", out, 5) == -ENOSPC);
	CHECK(pmon_report("power rates", out, sizeof(out)) > 0);
	CHECK(strstr(out, "load=111 samples=1 boosts=1") != NULL);
	pmon_rate(48000000, true);
	pmon_rate(48000000, false);
	pmon_rate(240000000, true);
	pmon_transition(8200, 8200);
	pmon_transition(7400, 8100);
	CHECK(pmon_report("power", out, sizeof(out)) > 0);
	CHECK(strstr(out, "radio=2,1,0,1,1") != NULL);
	CHECK(strstr(out, "hz=240000000 changes=2 clock_errors=1") != NULL);
	CHECK(strstr(out, "overhead_us=8100 peak_us=8200") != NULL);
#endif
	pmon_dark();
	pmon_press(PMON_SOURCES);
	pmon_press(PMON_TOUCH);
	pmon_visible();
	pmon_dark();
	pmon_press(PMON_WRIST);
	pmon_visible();
	CHECK(pmon_report("power", out, sizeof(out)) > 0);
	CHECK(strstr(out, "touch=1 wrist=1") != NULL);
	CHECK(pmon_report("power", out, 5) == -ENOSPC);
	CHECK(pmon_report("power reset", out, sizeof(out)) == -EINVAL);
#ifdef CONFIG_JANUS_POWER_TRACE
	wake_trace();
#endif
	printf("%d failure(s)\n", failures);
	exit(failures != 0);
}

int main(void)
{
	osal_kernel_init();
	if (!osal_thread_create("runner", runner, NULL, 8192, 10))
		return 1;
	osal_kernel_start();
	return 1;
}
