// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Spin deliberately to verify preemptive scheduling between apps and services.
 */
#include "harness.h"

#include "runtime/app.h"
#include "runtime/isolation/domain.h"

/* What a spinning app counts in */
struct spin_mem {
	uint32_t count;
} __attribute__((aligned(RTM_DOMAIN_ALIGN)));

static struct spin_mem s_spin[2];

/* Counts as fast as it can, never blocking */
static void app_spin(void *arg)
{
	struct spin_mem *m = arg;

	for (;;) {
		m->count++;
		/* The count is read by the runner: keep each one in memory */
		__asm__ volatile("" ::: "memory");
	}
}

void test_app_turns(void)
{
	struct rtm_block b[2] = {
		{ &s_spin[0], sizeof(s_spin[0]), RTM_MEM_WRITE },
		{ &s_spin[1], sizeof(s_spin[1]), RTM_MEM_WRITE },
	};
	struct rtm_app_config cfg = { .nblocks = 1, .entry = app_spin };
	uint32_t a, c, total;
	rtm_app_t app[2];

	rtm_init();
	for (int i = 0; i < 2; i++) {
		s_spin[i].count = 0;
		cfg.name = i == 0 ? "spin a" : "spin b";
		cfg.blocks = &b[i];
		cfg.arg = &s_spin[i];
		app[i] = rtm_app_create(&cfg);
		CHECK(app[i] != NULL);
		if (app[i] == NULL)
			return;
		CHECK_EQ(rtm_app_start(app[i]), RTM_OK);
	}

	/*
	 * Neither ever blocks. In 10 ms of 3 ms turns both get about half; without turns the first
	 * would get it all, and on the services' turns, CONFIG_TIMESLICE_SIZE ms, as well.
	 */
	osal_sleep_ms(10);
	a = s_spin[0].count;
	c = s_spin[1].count;
	for (int i = 0; i < 2; i++) {
		CHECK_EQ(rtm_app_kill(app[i]), RTM_OK);
		CHECK_EQ(rtm_app_wait(app[i], OSAL_WAIT_FOREVER), RTM_OK);
		CHECK_EQ(rtm_app_delete(app[i]), RTM_OK);
	}
	total = a + c;
	CHECK(a >= total / 4);
	CHECK(c >= total / 4);
}

/* When a spinning service thread started and stopped */
struct spin_span {
	uint32_t start;
	uint32_t end;
};

static struct spin_span s_span[2];

/* Longer than a service's turn, so that the second one starts before the first is done */
#define SERVICE_SPIN_MS (3 * CONFIG_TIMESLICE_SIZE)

/* Spins for SERVICE_SPIN_MS, never blocking */
static void service_spin(void *arg)
{
	struct spin_span *s = arg;

	s->start = osal_time_ms();
	/* Empty: the point is to run without blocking */
	while (osal_time_ms() - s->start < SERVICE_SPIN_MS)
		;
	s->end = osal_time_ms();
}

void test_service_turns(void)
{
	rtm_init();
	for (int i = 0; i < 2; i++) {
		CHECK(osal_thread_create(i == 0 ? "service a" : "service b", service_spin,
					 &s_span[i], STACK_SIZE, LOW_PRIO) != NULL);
	}
	osal_sleep_ms(3 * SERVICE_SPIN_MS);
	/*
	 * The second starts once the first has had a turn of Zephyr's length, not the apps' 3 ms,
	 * and before the first is done: without turns it would wait for all of it.
	 */
	CHECK(s_span[1].start - s_span[0].start >= CONFIG_TIMESLICE_SIZE / 2);
	CHECK(s_span[1].start < s_span[0].end);
}
