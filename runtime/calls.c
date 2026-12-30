// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The system calls apps make: one table, indexed by the numbers in runtime/abi.h, behind
 * isolation's system call entry.
 *
 * Every call runs on the calling app's thread, privileged, and checks its arguments itself:
 * what a pointer points to is copied in before it is looked at, through rtm_user_copy_from().
 */
#include "internal.h"

#include "runtime/isolation/user.h"
#include "osal/log.h"

#include <stdio.h>
#include <string.h>

LOG_MODULE_DECLARE(app, CONFIG_JANUS_APP_LOG_LEVEL);

static int call_version(struct rtm_app *app, const uintptr_t args[RTM_SYSCALL_ARGS])
{
	(void)app;
	(void)args;
	return RTM_ABI_VERSION;
}

/* The caller's thread is killed with the app, and ends as this call returns */
static int call_exit(struct rtm_app *app, const uintptr_t args[RTM_SYSCALL_ARGS])
{
	osal_irq_state_t key = osal_irq_lock();

	rtm_app_end_locked(app, RTM_END_EXITED, (int)args[0], NULL);
	osal_irq_unlock(key);
	return RTM_OK;
}

static int call_log(struct rtm_app *app, const uintptr_t args[RTM_SYSCALL_ARGS])
{
	char text[RTM_LOG_MAX];
	size_t len = args[1];

	if (len > sizeof(text))
		return RTM_EINVAL;
	if (rtm_user_copy_from(text, (const void *)args[0], len) != RTM_OK)
		return RTM_EFAULT;
	LOG_INF("%s: %.*s", app->name, (int)len, text);
	return RTM_OK;
}

/*
 * The app's own state topic, from the short name its code gives: copied in, made
 * "<app>/<short name>", and found among the app's topics, which are all state topics.
 * Nothing else can be named this way.
 */
static int find_own(struct rtm_app *app, const char *user_name, const struct dc_topic **found)
{
	char short_name[CONFIG_JANUS_APP_TOPIC_NAME_MAX];
	char name[RTM_NAME_MAX + 1 + CONFIG_JANUS_APP_TOPIC_NAME_MAX];
	const struct dc_topic *t;
	int ret;

	ret = rtm_user_copy_str(short_name, user_name, sizeof(short_name));
	if (ret != RTM_OK)
		return ret;
	if (short_name[0] == '\0' || strchr(short_name, '/') != NULL)
		return RTM_EINVAL;
	snprintf(name, sizeof(name), "%s/%s", app->name, short_name);
	t = dc_topic_find(name);
	if (t == NULL)
		return RTM_EINVAL;
	/* In the firmware's table and named after the app, but maybe not given to it */
	for (size_t i = 0; i < app->ntopics; i++) {
		if (app->topics[i] == t) {
			*found = t;
			return RTM_OK;
		}
	}
	return RTM_EINVAL;
}

/*
 * The value is copied in first, which checks that the app may read it, and so that it cannot
 * change while it is published; into the app's own buffer, as the call's stack is small
 */
static int call_publish(struct rtm_app *app, const uintptr_t args[RTM_SYSCALL_ARGS])
{
	const struct dc_topic *t;
	size_t size = args[2];
	int ret;

	ret = find_own(app, (const char *)args[0], &t);
	if (ret != RTM_OK)
		return ret;
	if (size != t->size)
		return RTM_EINVAL;
	if (rtm_user_copy_from(app->publish, (const void *)args[1], size) != RTM_OK)
		return RTM_EFAULT;
	return dc_publish(t, app->publish, size) == DC_OK ? RTM_OK : RTM_ERROR;
}

static int call_wait(struct rtm_app *app, const uintptr_t args[RTM_SYSCALL_ARGS])
{
	return rtm_events_wait(app, (void *)args[0], args[1], (uint32_t)args[2]);
}

static int (*const s_calls[])(struct rtm_app *app, const uintptr_t args[RTM_SYSCALL_ARGS]) = {
	[RTM_CALL_VERSION] = call_version, [RTM_CALL_EXIT] = call_exit, [RTM_CALL_LOG] = call_log,
	[RTM_CALL_PUBLISH] = call_publish, [RTM_CALL_WAIT] = call_wait,
};

int rtm_calls_dispatch(uint32_t nr, const uintptr_t args[RTM_SYSCALL_ARGS])
{
	struct rtm_app *app = rtm_app_current();

	if (app == NULL || nr >= sizeof(s_calls) / sizeof(s_calls[0]) || s_calls[nr] == NULL)
		return RTM_ENOSYS;
	return s_calls[nr](app, args);
}
