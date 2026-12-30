// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Runtime tests: the runner.
 *
 * Timing uses QEMU instruction counting. Fault tests require CONFIG_USERSPACE.
 */
#include "harness.h"

#include "runtime/app.h"
#include "runtime/isolation/domain.h"
#include "runtime/isolation/thread.h"

#include "datacenter/fields.h"

#include <stdlib.h>

int test_failures;

static const struct dc_field main_fields[] = {
	DC_FIELD(struct test_main, count, DC_S32),
};

struct test_raw {
	uint8_t b;
};

static const struct dc_field raw_fields[] = {
	DC_FIELD(struct test_raw, b, DC_U8),
};

DC_STATE_DEFINE(t_main, "tapp/main", struct test_main, main_fields);
RTM_APP_EVENTS_DEFINE(t_ui, "tapp");
DC_STATE_DEFINE(t_other, "other/main", struct test_main, main_fields);
RTM_APP_EVENTS_DEFINE(t_other_ui, "other");
DC_STATE_DEFINE(t_nested, "tapp/a/b", struct test_main, main_fields);
DC_EVENT_DEFINE(t_raw, "tapp/raw", struct test_raw, 4, raw_fields);

static const struct dc_topic *const s_topics[] = {
	&t_main, &t_ui, &t_other, &t_other_ui, &t_nested, &t_raw,
};
bool created_before_start;
int init_before_start;
int rtm_init_before_start;

static void run(const char *name, void (*fn)(void))
{
	int before = test_failures;
	uint32_t t0 = osal_time_ms();

	fn();
	printf("%s - %s (at %u ms, took %u ms)\n", test_failures == before ? "ok" : "not ok", name,
	       (unsigned int)t0, (unsigned int)(osal_time_ms() - t0));
}

static void runner(void *arg)
{
	(void)arg;

	run("protection domains", test_domain);
	run("system calls", test_syscall);
	run("app threads", test_restricted);
	run("user memory", test_user_copy);
	run("user strings", test_user_str);
	run("kill", test_kill);
	run("stack use", test_stack_used);
	run("thread queries", test_thread_queries);
	run("apps: config", test_app_config);
	run("apps: return", test_app_return);
	run("apps: kill", test_app_kill);
	run("apps: kill in a call", test_app_kill_in_call);
	run("apps: who may manage them", test_app_callers);
	run("apps: calls", test_app_calls);
	run("apps: suspend", test_app_suspend);
	run("apps: suspend in a call", test_app_suspend_in_call);
	run("abi", test_abi);
	run("apps: topics", test_app_topics);
	run("apps: publish", test_publish);
	run("apps: wait", test_wait);
#ifdef CONFIG_USERSPACE
	run("no heap for app threads", test_no_heap);
	run("faults", test_fault);
	run("apps: fault", test_app_fault);
#endif
	run("apps: take turns", test_app_turns);
	run("services: take turns", test_service_turns);

	printf("%d failure(s)\n", test_failures);
	exit(test_failures == 0 ? 0 : 1);
}

static void never_runs(void *arg)
{
	(void)arg;
}

int main(void)
{
	rtm_domain_t d;

	osal_kernel_init();
	init_before_start = rtm_thread_init();
	rtm_init_before_start = rtm_init();
	if (dc_init(s_topics, DC_ARRAY_SIZE(s_topics)) != DC_OK) {
		printf("cannot start the data center\n");
		return 1;
	}
	d = rtm_domain_create();
	created_before_start =
		rtm_thread_create(d, "early", never_runs, NULL, STACK_SIZE, HIGH_PRIO) != NULL;
	rtm_domain_delete(d);
	if (osal_thread_create("runner", runner, NULL, STACK_SIZE, RUNNER_PRIO) == NULL) {
		printf("cannot create the runner thread\n");
		return 1;
	}
	osal_kernel_start();
	return 1;
}
