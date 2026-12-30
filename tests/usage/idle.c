// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The CPU's real waits, told to the power diary by the program's idle hooks (main/power_idle.c):
 * a wait that a thread's own time limit ends has the thread's name, one that a kernel timer ends
 * has none.
 */
#include "../common/check.h"
#include "osal/osal.h"
#include "trace/usage.h"
#include "usage_core.h"

#include <zephyr/kernel.h>

#include <stdlib.h>

#define WAITS 20

int test_failures;

/* How often a source ended a light wait in the dark */
static unsigned ended_by(enum usage_name_kind kind, const char *name)
{
	const struct usage_part *part = &usage.part[usage.open];
	struct usage_waker row;
	unsigned n = 0;

	for (unsigned id = 0; id < USAGE_IDS; id++) {
		if (usage_part_waker(part, id, &row) && id < USAGE_OTHER &&
		    usage.names[id].kind == kind && !strcmp(usage_name(id), name))
			n += row.idle;
	}
	return n;
}

int main(void)
{
	struct k_timer timer;
	unsigned own, timers;

	k_thread_name_set(k_current_get(), "sleeper");
	usage_begin(1, 0);
	usage_restored();
	for (int i = 0; i < WAITS; i++)
		k_sleep(K_MSEC(5));
	own = ended_by(USAGE_WAIT, "sleeper");
	timers = ended_by(USAGE_WAKE, "timer");
	CHECK_EQ(own, WAITS);
	CHECK_EQ(timers, 0);

	/* The thread that waits for the timer has set no limit of its own */
	k_timer_init(&timer, NULL, NULL);
	k_timer_start(&timer, K_MSEC(5), K_MSEC(5));
	for (int i = 0; i < WAITS; i++)
		k_timer_status_sync(&timer);
	k_timer_stop(&timer);
	CHECK_EQ(ended_by(USAGE_WAIT, "sleeper"), own);
	CHECK_EQ(ended_by(USAGE_WAKE, "timer"), WAITS);

	/* With the panel lit the frames are the reason, and nothing is counted */
	usage_set(USAGE_PANEL, 50);
	for (int i = 0; i < WAITS; i++)
		k_sleep(K_MSEC(5));
	CHECK_EQ(ended_by(USAGE_WAIT, "sleeper"), own);

	printf("%d failure(s)\n", test_failures);
	exit(test_failures == 0 ? 0 : 1);
}
