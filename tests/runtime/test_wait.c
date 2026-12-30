// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Runtime tests: apps wait for their events. They come in order, the oldest go when the inbox
 * is full, waits time out, and an app waiting for good can still be suspended and killed.
 *
 * The app runs below the runner: the events the runner publishes before it blocks are all
 * there by the time the app looks.
 */
#include "harness.h"

#include "runtime/app.h"

#include <string.h>

/* The app's block */
struct wait_mem {
	struct rtm_event ev;
	/* What the last wait returned, and how many returned an event or timed out */
	int32_t last;
	uint32_t got;
	uint32_t timeouts;
	/* The first letter of the callback of each event, in order */
	char seen[48];
	/* Set by the runner: how long to sleep after the first event */
	uint32_t pause_ms;
	/* For app_timed(): what its calls returned, and how long they took */
	int32_t r[6];
	uint32_t took[2];
	uint32_t done;
} __attribute__((aligned(RTM_DOMAIN_ALIGN)));

static struct wait_mem s_wm;

/* Kernel memory: an app may not have the kernel write there */
static struct rtm_event s_kernel_ev;

static int wait_event(void *buf, size_t size, uint32_t timeout_ms)
{
	return rtm_syscall(RTM_CALL_WAIT, (uintptr_t)buf, size, timeout_ms, 0);
}

/* Waits for good, again and again, keeping what it gets */
static void app_waiter(void *arg)
{
	struct wait_mem *m = arg;

	for (;;) {
		m->last = wait_event(&m->ev, sizeof(m->ev), RTM_FOREVER);
		if (m->last == RTM_ETIMEOUT) {
			m->timeouts++;
			continue;
		}
		if (m->last != (int32_t)sizeof(m->ev))
			continue;
		if (m->got < sizeof(m->seen) - 1)
			m->seen[m->got] = m->ev.callback[0];
		m->got++;
		if (m->got == 1 && m->pause_ms > 0)
			osal_sleep_ms(m->pause_ms);
	}
}

/* Waits that time out, and waits that are wrong */
static void app_timed(void *arg)
{
	struct wait_mem *m = arg;
	uint32_t t0;

	t0 = test_next_tick();
	m->r[0] = wait_event(&m->ev, sizeof(m->ev), 10);
	m->took[0] = osal_time_ms() - t0;
	/* The first wait ended at a tick, so this one has nearly all of the next ms */
	t0 = osal_time_ms();
	m->r[1] = wait_event(&m->ev, sizeof(m->ev), 0);
	m->took[1] = osal_time_ms() - t0;
	m->r[2] = wait_event(&m->ev, sizeof(m->ev) - 1, 0);
	m->done = 1;
	/* The runner publishes one: it goes nowhere first, then here */
	osal_sleep_ms(10);
	m->r[3] = wait_event(&s_kernel_ev, sizeof(s_kernel_ev), 0);
	m->r[4] = wait_event(&m->ev, sizeof(m->ev) + 8, 0);
	m->r[5] = wait_event(&m->ev, sizeof(m->ev), 0);
	m->done = 2;
}

/* No events: it may not wait for any */
static void app_no_events(void *arg)
{
	struct wait_mem *m = arg;

	m->r[0] = wait_event(&m->ev, sizeof(m->ev), 0);
	m->done = 1;
}

static rtm_app_t make(void (*entry)(void *), const struct dc_topic *events)
{
	struct rtm_block b = { &s_wm, sizeof(s_wm), RTM_MEM_WRITE };
	struct rtm_app_config cfg = {
		.name = "tapp",
		.blocks = &b,
		.nblocks = 1,
		.entry = entry,
		.arg = &s_wm,
		.events = events,
	};

	memset(&s_wm, 0, sizeof(s_wm));
	return rtm_app_create(&cfg);
}

static void send(const char *callback)
{
	struct rtm_event ev = { .code = RTM_EVENT_CLICKED };

	strncpy(ev.callback, callback, sizeof(ev.callback) - 1);
	CHECK_EQ(dc_publish(&t_ui, &ev, sizeof(ev)), DC_OK);
}

static void end(rtm_app_t app)
{
	CHECK_EQ(rtm_app_kill(app), RTM_OK);
	CHECK_EQ(rtm_app_wait(app, OSAL_WAIT_FOREVER), RTM_OK);
	CHECK_EQ(rtm_app_delete(app), RTM_OK);
}

static void check_order(void)
{
	rtm_app_t app = make(app_waiter, &t_ui);

	CHECK(app != NULL);
	if (app == NULL)
		return;
	CHECK_EQ(rtm_app_start(app), RTM_OK);
	osal_sleep_ms(1);
	send("a");
	send("b");
	send("c");
	osal_sleep_ms(1);
	CHECK_EQ(s_wm.got, 3);
	CHECK(strcmp(s_wm.seen, "abc") == 0);
	CHECK_EQ(s_wm.last, sizeof(struct rtm_event));
	CHECK(strcmp(s_wm.ev.callback, "c") == 0);
	CHECK_EQ(s_wm.ev.code, RTM_EVENT_CLICKED);
	CHECK_EQ(rtm_app_events_dropped(app), 0);
	print_call_stack("tapp", "wait");
	end(app);
}

/*
 * 16 events, the topic's queue full: the first call moves them all into the inbox and takes
 * "a"; the app then sleeps while 16 more come, which the next call moves in as well. Only 16 fit:
 * the 15 left of the first go, and the app gets the 16 new ones.
 */
static void check_full(void)
{
	const char *first = "abcdefghijklmnop", *second = "ABCDEFGHIJKLMNOP";
	rtm_app_t app = make(app_waiter, &t_ui);
	char want[40];

	CHECK_EQ(CONFIG_JANUS_APP_EVENT_QUEUE_LEN, 16);
	CHECK(app != NULL);
	if (app == NULL)
		return;
	s_wm.pause_ms = 10;
	for (int i = 0; i < 16; i++) {
		char c[2] = { first[i], '\0' };

		send(c);
	}
	CHECK_EQ(rtm_app_start(app), RTM_OK);
	osal_sleep_ms(1);
	CHECK_EQ(s_wm.got, 1);
	for (int i = 0; i < 16; i++) {
		char c[2] = { second[i], '\0' };

		send(c);
	}
	osal_sleep_ms(20);
	snprintf(want, sizeof(want), "a%s", second);
	CHECK(strcmp(s_wm.seen, want) == 0);
	CHECK_EQ(s_wm.got, 17);
	CHECK_EQ(rtm_app_events_dropped(app), 15);
	end(app);
}

static void check_timed(void)
{
	bool enforced = rtm_domain_enforced();
	rtm_app_t app = make(app_timed, &t_ui);

	CHECK(app != NULL);
	if (app == NULL)
		return;
	CHECK_EQ(rtm_app_start(app), RTM_OK);
	osal_sleep_ms(15);
	CHECK_EQ(s_wm.done, 1);
	CHECK_EQ(s_wm.r[0], RTM_ETIMEOUT);
	CHECK_EQ(s_wm.took[0], 10);
	CHECK_EQ(s_wm.r[1], RTM_ETIMEOUT);
	CHECK_EQ(s_wm.took[1], 0);
	CHECK_EQ(s_wm.r[2], RTM_EINVAL);

	/* The kernel's memory fails and keeps the event, a larger buffer gets it, then nothing */
	send("k");
	CHECK_EQ(rtm_app_wait(app, OSAL_WAIT_FOREVER), RTM_OK);
	CHECK_EQ(s_wm.done, 2);
	CHECK_EQ(s_wm.r[3], enforced ? RTM_EFAULT : (int32_t)sizeof(struct rtm_event));
	CHECK_EQ(s_wm.r[4], enforced ? (int32_t)sizeof(struct rtm_event) : RTM_ETIMEOUT);
	CHECK_EQ(s_wm.r[5], RTM_ETIMEOUT);
	if (enforced)
		CHECK(strcmp(s_wm.ev.callback, "k") == 0);
	CHECK_EQ(rtm_app_delete(app), RTM_OK);

	app = make(app_no_events, NULL);
	CHECK(app != NULL);
	if (app == NULL)
		return;
	CHECK_EQ(rtm_app_start(app), RTM_OK);
	CHECK_EQ(rtm_app_wait(app, OSAL_WAIT_FOREVER), RTM_OK);
	CHECK_EQ(s_wm.r[0], RTM_EINVAL);
	CHECK_EQ(rtm_app_delete(app), RTM_OK);
}

/* Waiting for good, it is suspended, gets nothing meanwhile, and goes on once resumed */
static void check_suspend(void)
{
	rtm_app_t app = make(app_waiter, &t_ui);

	CHECK(app != NULL);
	if (app == NULL)
		return;
	CHECK_EQ(rtm_app_start(app), RTM_OK);
	osal_sleep_ms(1);
	CHECK_EQ(rtm_app_suspend(app), RTM_OK);
	osal_sleep_ms(1);
	send("s");
	osal_sleep_ms(5);
	CHECK_EQ(s_wm.got, 0);
	CHECK_EQ(s_wm.timeouts, 0);
	CHECK_EQ(rtm_app_resume(app), RTM_OK);
	osal_sleep_ms(1);
	CHECK_EQ(s_wm.timeouts, 1);
	CHECK_EQ(s_wm.got, 1);
	CHECK(strcmp(s_wm.seen, "s") == 0);
	send("t");
	osal_sleep_ms(1);
	CHECK(strcmp(s_wm.seen, "st") == 0);

	/* Killed while waiting for good: it ends at once */
	CHECK_EQ(rtm_app_kill(app), RTM_OK);
	CHECK_EQ(rtm_app_wait(app, 1), RTM_OK);
	CHECK_EQ(rtm_app_end_reason(app), RTM_END_KILLED);
	CHECK_EQ(rtm_app_delete(app), RTM_OK);
}

void test_wait(void)
{
	rtm_init();
	check_order();
	check_full();
	check_timed();
	check_suspend();
}
