// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * gui tests: the main loop wakes up for data, and runs its callbacks on the gui thread.
 */
#include "harness.h"

#include "gui/gui.h"

#include <string.h>

/* Set by on_count(), on the gui thread; read by the runner after it blocked */
static struct {
	int32_t n;
	uint32_t at;
	char thread[16];
	unsigned int calls;
} s_seen;

static unsigned int s_polls;
static bool dark;
static bool pending;
static unsigned int revealed;

static void on_count(const struct dc_topic *t, const void *data, void *user)
{
	const struct test_count *c = data;

	(void)t;
	(void)user;
	s_seen.n = c->n;
	s_seen.at = osal_time_ms();
	strncpy(s_seen.thread, thread_name(), sizeof(s_seen.thread) - 1);
	s_seen.calls++;
	if (dark) {
		pending = true;
		gui_wake();
	}
}

static void poll(void)
{
	s_polls++;
	if (pending) {
		pending = false;
		revealed++;
	}
	gui_set_dark(dark);
}

static void loop_entry(void *arg)
{
	(void)arg;
	/* Far longer than any check waits: only the data can wake it in time */
	gui_run(poll, 1000);
}

static void republish(const struct dc_topic *t, const void *data, void *user)
{
	struct test_count next = *(const struct test_count *)data;
	int *remaining = user;
	if (--*remaining > 0) {
		next.n++;
		CHECK_EQ(dc_publish(t, &next, sizeof(next)), DC_OK);
	}
}

static void count_tick(lv_timer_t *timer)
{
	unsigned int *count = lv_timer_get_user_data(timer);

	(*count)++;
}

static void dark_dispatch(void)
{
	unsigned int ticks = 0;
	lv_timer_t *timer = lv_timer_create(count_tick, 1, &ticks);
	struct test_count c = { .n = 14 };
	dc_sub_t sub = dc_subscribe(&test_count, gui_dc_exec(), on_count, NULL);

	CHECK(sub != NULL);
	gui_set_dark(true);
	CHECK_EQ(dc_publish(&test_count, &c, sizeof(c)), DC_OK);
	osal_sleep_ms(15);
	CHECK_EQ(gui_step(), OSAL_WAIT_FOREVER);
	CHECK_EQ(s_seen.n, 14);
	CHECK_EQ(ticks, 0);
	gui_set_dark(false);
	gui_step();
	CHECK_EQ(ticks, 1);
	lv_timer_delete(timer);
	dc_unsubscribe(sub);
	memset(&s_seen, 0, sizeof(s_seen));
}

static void budget(void)
{
	int remaining = 32;
	struct test_count c = { .n = 75 };
	dc_sub_t sub = dc_subscribe(&test_count, gui_dc_exec(), republish, &remaining);
	CHECK(sub != NULL);
	CHECK_EQ(dc_publish(&test_count, &c, sizeof(c)), DC_OK);
	CHECK_EQ(gui_step(), 0);
	CHECK(remaining >= 24 && remaining < 32);
	for (int i = 0; i < 32 && remaining; i++)
		gui_step();
	CHECK_EQ(remaining, 0);
	dc_unsubscribe(sub);
}

void test_loop(void)
{
	struct test_count c = { 0 };
	dc_sub_t sub;
	uint32_t t0;

	CHECK(gui_dc_exec() != NULL);
	dark_dispatch();
	budget();
	sub = dc_subscribe(&test_count, gui_dc_exec(), on_count, NULL);
	CHECK(sub != NULL);

	/* On the runner, gui_step() runs what is pending */
	c.n = 1;
	CHECK_EQ(dc_publish(&test_count, &c, sizeof(c)), DC_OK);
	CHECK_EQ(s_seen.calls, 0);
	gui_step();
	CHECK_EQ(s_seen.calls, 1);
	CHECK_EQ(s_seen.n, 1);
	CHECK(strcmp(s_seen.thread, "runner") == 0);

	/*
	 * From now on only the loop thread runs the gui. It goes to sleep for up to 1000 ms at
	 * once: LVGL has nothing to draw. A publish wakes it in the same ms, above the runner.
	 */
	CHECK(osal_thread_create("gui", loop_entry, NULL, STACK_SIZE, LOOP_PRIO) != NULL);
	CHECK(s_polls >= 1);
	osal_sleep_ms(50);
	t0 = osal_time_ms();
	c.n = 2;
	CHECK_EQ(dc_publish(&test_count, &c, sizeof(c)), DC_OK);
	CHECK_EQ(s_seen.calls, 2);
	CHECK_EQ(s_seen.n, 2);
	CHECK_EQ(s_seen.at, t0);
	CHECK(strcmp(s_seen.thread, "gui") == 0);

	/* The same loop waits without periodic turns while dark. A data
	 * publication and a key producer can each wake it independently. */
	dark = true;
	gui_wake();
	osal_sleep_ms(5);
	{
		unsigned int before = s_polls;

		osal_sleep_ms(100);
		CHECK_EQ(s_polls, before);
		c.n = 4;
		CHECK_EQ(dc_publish(&test_count, &c, sizeof(c)), DC_OK);
		CHECK_EQ(s_seen.n, 4);
		CHECK_EQ(revealed, 1);
		CHECK(!pending);
		before = s_polls;
		osal_sleep_ms(10);
		CHECK_EQ(s_polls, before);
		gui_wake();
		CHECK(s_polls > before);
		before = s_polls;
		dark = false;
		gui_wake();
		CHECK(s_polls > before);
	}

	/* Once unsubscribed, nothing more arrives */
	osal_sleep_ms(10);
	dc_unsubscribe(sub);
	c.n = 3;
	CHECK_EQ(dc_publish(&test_count, &c, sizeof(c)), DC_OK);
	osal_sleep_ms(10);
	CHECK_EQ(s_seen.calls, 3);
}
