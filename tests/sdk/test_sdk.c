// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * sdk tests: an app written on the sdk alone publishes its state, has its callbacks run by name,
 * and runs them for good. The runner publishes its events, on tapp/ui, and kills it.
 *
 * The app's globals are in its one block, s_mem. It runs below the runner: what the runner
 * publishes before it blocks has all reached the app by the time the runner looks again.
 */
#include "runtime/app.h"
#include "runtime/isolation/domain.h"
#include "sdk/sdk.h"

#include "datacenter/fields.h"
#include "osal/osal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define RUNNER_PRIO 10
#define STACK_SIZE  (8 * 1024)

static int s_failures;

#define CHECK(cond)                                                              \
	do {                                                                     \
		if (!(cond)) {                                                   \
			printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
			s_failures++;                                            \
		}                                                                \
	} while (0)

#define CHECK_EQ(a, b)                                                                            \
	do {                                                                                      \
		long long a_ = (long long)(a), b_ = (long long)(b);                               \
		if (a_ != b_) {                                                                   \
			printf("  FAIL %s:%d: %s == %s (%lld != %lld)\n", __FILE__, __LINE__, #a, \
			       #b, a_, b_);                                                       \
			s_failures++;                                                             \
		}                                                                                 \
	} while (0)

struct test_main {
	int32_t count;
};

static const struct dc_field main_fields[] = {
	DC_FIELD(struct test_main, count, DC_S32),
};

DC_STATE_DEFINE(t_main, "tapp/main", struct test_main, main_fields);
RTM_APP_EVENTS_DEFINE(t_ui, "tapp");

static const struct dc_topic *const s_table[] = { &t_main, &t_ui };
static const struct dc_topic *const s_topics[] = { &t_main };

/* The app's block: its globals */
static struct {
	int32_t r[4];
	uint32_t stage;
	uint32_t taps;
	uint32_t holds;
	char user_data[CONFIG_JANUS_APP_EVENT_DATA_MAX];
	uint32_t code;
} __attribute__((aligned(RTM_DOMAIN_ALIGN))) s_mem;

static void on_tap(const struct sdk_event *e)
{
	s_mem.taps++;
	strncpy(s_mem.user_data, e->user_data, sizeof(s_mem.user_data) - 1);
	s_mem.code = e->code;
}

static void on_hold(const struct sdk_event *e)
{
	(void)e;
	s_mem.holds++;
}

static const struct sdk_handler s_handlers[] = {
	{ "tap", on_tap },
	{ "hold", on_hold },
	{ NULL, NULL },
};

static void app_entry(void *arg)
{
	struct test_main v = { 5 };

	(void)arg;
	s_mem.r[0] = sdk_publish("main", &v, sizeof(v));
	s_mem.r[1] = sdk_wait(s_handlers, RTM_FOREVER);
	s_mem.r[2] = sdk_wait(s_handlers, RTM_FOREVER);
	s_mem.r[3] = sdk_wait(s_handlers, 0);
	s_mem.stage = 1;
	sdk_run(s_handlers);
	s_mem.stage = 2;
}

static rtm_app_t make(const struct dc_topic *events)
{
	struct rtm_block b = { &s_mem, sizeof(s_mem), RTM_MEM_WRITE };
	struct rtm_app_config cfg = {
		.name = "tapp",
		.blocks = &b,
		.nblocks = 1,
		.entry = app_entry,
		.topics = s_topics,
		.ntopics = 1,
		.events = events,
	};

	memset(&s_mem, 0, sizeof(s_mem));
	return rtm_app_create(&cfg);
}

static void send(const char *callback, const char *data, uint32_t code)
{
	struct rtm_event ev = { .code = code };

	strncpy(ev.callback, callback, sizeof(ev.callback) - 1);
	strncpy(ev.user_data, data, sizeof(ev.user_data) - 1);
	CHECK_EQ(dc_publish(&t_ui, &ev, sizeof(ev)), DC_OK);
}

static void check_app(void)
{
	struct test_main v = { 0 };
	rtm_app_t app = make(&t_ui);

	CHECK(app != NULL);
	if (app == NULL)
		return;
	CHECK_EQ(rtm_app_start(app), RTM_OK);
	osal_sleep_ms(1);
	CHECK_EQ(s_mem.r[0], RTM_OK);
	CHECK_EQ(dc_read(&t_main, &v, sizeof(v)), DC_OK);
	CHECK_EQ(v.count, 5);

	/* Its callback by name, with what the page passed it */
	send("tap", "first", RTM_EVENT_CLICKED);
	osal_sleep_ms(1);
	CHECK_EQ(s_mem.r[1], 1);
	CHECK_EQ(s_mem.taps, 1);
	CHECK(strcmp(s_mem.user_data, "first") == 0);
	CHECK_EQ(s_mem.code, RTM_EVENT_CLICKED);

	/* One it has not: logged as "tapp: no callback nope"; then nothing comes in time */
	send("nope", "", RTM_EVENT_PRESSED);
	osal_sleep_ms(1);
	CHECK_EQ(s_mem.r[2], 0);
	CHECK_EQ(s_mem.r[3], RTM_ETIMEOUT);
	CHECK_EQ(s_mem.stage, 1);

	/* Then for good */
	send("tap", "again", RTM_EVENT_RELEASED);
	send("hold", "", RTM_EVENT_LONG_PRESSED);
	send("tap", "", RTM_EVENT_CLICKED);
	osal_sleep_ms(1);
	CHECK_EQ(s_mem.taps, 3);
	CHECK_EQ(s_mem.holds, 1);
	/* Suspended and resumed, it goes on waiting */
	CHECK_EQ(rtm_app_suspend(app), RTM_OK);
	CHECK_EQ(rtm_app_resume(app), RTM_OK);
	send("tap", "", RTM_EVENT_CLICKED);
	osal_sleep_ms(1);
	CHECK_EQ(s_mem.taps, 4);
	CHECK_EQ(s_mem.stage, 1);
	CHECK_EQ(rtm_app_kill(app), RTM_OK);
	CHECK_EQ(rtm_app_wait(app, OSAL_WAIT_FOREVER), RTM_OK);
	CHECK_EQ(rtm_app_delete(app), RTM_OK);
}

/* An app that takes no events: logged, and it exits with why */
static void check_no_events(void)
{
	rtm_app_t app = make(NULL);

	CHECK(app != NULL);
	if (app == NULL)
		return;
	CHECK_EQ(rtm_app_start(app), RTM_OK);
	CHECK_EQ(rtm_app_wait(app, OSAL_WAIT_FOREVER), RTM_OK);
	CHECK_EQ(s_mem.r[1], RTM_EINVAL);
	CHECK_EQ(s_mem.stage, 1);
	CHECK_EQ(rtm_app_end_reason(app), RTM_END_EXITED);
	CHECK_EQ(rtm_app_exit_code(app), RTM_EINVAL);
	CHECK_EQ(rtm_app_delete(app), RTM_OK);
}

static void runner(void *arg)
{
	(void)arg;
	rtm_init();
	check_app();
	printf("%s - app\n", s_failures == 0 ? "ok" : "not ok");
	check_no_events();
	printf("%d failure(s)\n", s_failures);
	exit(s_failures == 0 ? 0 : 1);
}

int main(void)
{
	osal_kernel_init();
	if (dc_init(s_table, DC_ARRAY_SIZE(s_table)) != DC_OK) {
		printf("cannot start the data center\n");
		return 1;
	}
	if (osal_thread_create("runner", runner, NULL, STACK_SIZE, RUNNER_PRIO) == NULL) {
		printf("cannot create the runner thread\n");
		return 1;
	}
	osal_kernel_start();
	return 1;
}
