// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Runtime tests: apps publish their state. An app names its own topics by their short names,
 * and nothing else: not another app's, not one it was not given, not an event topic.
 */
#include "harness.h"

#include "internal.h"

#include "runtime/app.h"

#include <string.h>

/* The app's block: what each call returned, in the order it made them */
struct pub_mem {
	int32_t r[16];
	struct test_main value;
	uint32_t done;
} __attribute__((aligned(RTM_DOMAIN_ALIGN)));

static struct pub_mem s_pub;

/* Kernel memory: an app may not hand it to the kernel */
static struct test_main s_kernel_value = { 99 };
static char s_kernel_name[8] = "main";

static int publish(const char *name, const void *data, size_t size)
{
	return rtm_syscall(RTM_CALL_PUBLISH, (uintptr_t)name, (uintptr_t)data, size, 0);
}

/* One name too long to be a short name, CONFIG_JANUS_APP_TOPIC_NAME_MAX letters */
static const char s_long[] = "abcdefghijklmnopqrstuvwxyz0123456789abcdefghijklmnopqrstuvwxyz";

static void app_publish(void *arg)
{
	struct pub_mem *m = arg;
	char too_long[CONFIG_JANUS_APP_TOPIC_NAME_MAX + 1];
	int n = 0;

	memcpy(too_long, s_long, CONFIG_JANUS_APP_TOPIC_NAME_MAX);
	too_long[CONFIG_JANUS_APP_TOPIC_NAME_MAX] = '\0';
	m->value.count = 7;
	m->r[n++] = publish("main", &m->value, sizeof(m->value));
	m->value.count = 8;
	m->r[n++] = publish("main", &m->value, sizeof(m->value));
	/* The size must be the topic's, exactly */
	m->r[n++] = publish("main", &m->value, sizeof(m->value) - 1);
	m->r[n++] = publish("main", &m->value, sizeof(m->value) + 1);
	/* Its event topic; another app's, which a '/' would have to reach; nothing */
	m->r[n++] = publish("ui", &m->value, sizeof(struct rtm_event));
	m->r[n++] = publish("../other/main", &m->value, sizeof(m->value));
	m->r[n++] = publish("a/b", &m->value, sizeof(m->value));
	m->r[n++] = publish("", &m->value, sizeof(m->value));
	m->r[n++] = publish("none", &m->value, sizeof(m->value));
	m->r[n++] = publish(too_long, &m->value, sizeof(m->value));
	/* The kernel's memory, as the value or as the name */
	m->r[n++] = publish("main", &s_kernel_value, sizeof(s_kernel_value));
	m->r[n++] = publish(s_kernel_name, &m->value, sizeof(m->value));
	m->done = 1;
	/* Let the preemptive runner measure the stack without another system call. */
	for (;;)
		;
}

/* What it calls when given no topics: its own name finds nothing */
static void app_publish_ungiven(void *arg)
{
	struct pub_mem *m = arg;

	m->value.count = 5;
	m->r[0] = publish("main", &m->value, sizeof(m->value));
	m->done = 1;
}

static rtm_app_t make(void (*entry)(void *), const struct dc_topic *const *topics, size_t ntopics)
{
	struct rtm_block b = { &s_pub, sizeof(s_pub), RTM_MEM_WRITE };
	struct rtm_app_config cfg = {
		.name = "tapp",
		.blocks = &b,
		.nblocks = 1,
		.entry = entry,
		.arg = &s_pub,
		.topics = topics,
		.ntopics = ntopics,
		.events = &t_ui,
	};

	memset(&s_pub, 0, sizeof(s_pub));
	return rtm_app_create(&cfg);
}

struct thread_found {
	const char *name;
	rtm_thread_t t;
};

static void find_thread(const struct k_thread *thread, void *user)
{
	struct thread_found *f = user;
	const char *name = k_thread_name_get((k_tid_t)thread);

	if (name != NULL && strcmp(name, f->name) == 0)
		f->t = CONTAINER_OF(thread, struct rtm_thread, thread);
}

rtm_thread_t app_thread(const char *name)
{
	struct thread_found f = { name, NULL };

	k_thread_foreach(find_thread, &f);
	return f.t;
}

void print_call_stack(const char *name, const char *what)
{
	rtm_thread_t t = app_thread(name);
	size_t stack = 0, call = 0;

	CHECK(t != NULL);
	if (t == NULL)
		return;
	CHECK_EQ(rtm_thread_stack_used(t, &stack, &call), RTM_OK);
	printf("  %s: %u bytes of the system call stack\n", what, (unsigned int)call);
#ifdef CONFIG_USERSPACE
	CHECK(call < CONFIG_PRIVILEGED_STACK_SIZE);
#endif
}

void test_publish(void)
{
	static const struct dc_topic *const mine[] = { &t_main };
	/* What each call of app_publish() returns, in order */
	const int32_t want[] = {
		RTM_OK,
		RTM_OK,
		RTM_EINVAL,
		RTM_EINVAL,
		RTM_EINVAL,
		RTM_EINVAL,
		RTM_EINVAL,
		RTM_EINVAL,
		RTM_EINVAL,
		RTM_EINVAL,
		rtm_domain_enforced() ? RTM_EFAULT : RTM_OK,
		rtm_domain_enforced() ? RTM_EFAULT : RTM_OK,
	};
	struct test_main v = { 0 };
	rtm_app_t app;

	rtm_init();
	app = make(app_publish, mine, 1);
	CHECK(app != NULL);
	if (app == NULL)
		return;
	CHECK_EQ(rtm_app_start(app), RTM_OK);
	/* Runs below the runner: done by the time the runner looks again */
	osal_sleep_ms(5);
	CHECK_EQ(s_pub.done, 1);
	for (size_t i = 0; i < DC_ARRAY_SIZE(want); i++) {
		if (s_pub.r[i] != want[i])
			printf("  call %u returned %d\n", (unsigned int)i, (int)s_pub.r[i]);
		CHECK_EQ(s_pub.r[i], want[i]);
	}
	/*
	 * The last that went through was the 8. Where nothing is enforced, the kernel's value got
	 * through as well, the 99, then the app's 8 once more, under the kernel's name.
	 */
	CHECK_EQ(dc_read(&t_main, &v, sizeof(v)), DC_OK);
	CHECK_EQ(v.count, 8);
	print_call_stack("tapp", "publish");
	CHECK_EQ(rtm_app_kill(app), RTM_OK);
	CHECK_EQ(rtm_app_wait(app, OSAL_WAIT_FOREVER), RTM_OK);
	CHECK_EQ(rtm_app_delete(app), RTM_OK);

	/* tapp/main is named after it, but it was not given it */
	app = make(app_publish_ungiven, NULL, 0);
	CHECK(app != NULL);
	if (app == NULL)
		return;
	CHECK_EQ(rtm_app_start(app), RTM_OK);
	CHECK_EQ(rtm_app_wait(app, OSAL_WAIT_FOREVER), RTM_OK);
	CHECK_EQ(s_pub.r[0], RTM_EINVAL);
	CHECK_EQ(dc_read(&t_main, &v, sizeof(v)), DC_OK);
	CHECK_EQ(v.count, 8);
	CHECK_EQ(rtm_app_delete(app), RTM_OK);
}
