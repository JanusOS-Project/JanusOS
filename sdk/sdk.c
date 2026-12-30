// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The app's side of its system calls. In an app, in user mode: no global variables, and the
 * event on the caller's stack.
 */
#include "sdk/sdk.h"

#include "runtime/abi.h"
#include "runtime/isolation/syscall.h"

#include <string.h>

/*
 * Log a and b as one line. Not with snprintf(): the C library may keep state of its own, in
 * memory an app does not have.
 */
static void sdk_log(const char *a, const char *b)
{
	char line[RTM_LOG_MAX];
	size_t na = strlen(a), nb = strlen(b);

	if (na > sizeof(line))
		na = sizeof(line);
	if (nb > sizeof(line) - na)
		nb = sizeof(line) - na;
	memcpy(line, a, na);
	memcpy(line + na, b, nb);
	rtm_syscall(RTM_CALL_LOG, (uintptr_t)line, na + nb, 0, 0);
}

int sdk_publish(const char *name, const void *data, size_t size)
{
	return rtm_syscall(RTM_CALL_PUBLISH, (uintptr_t)name, (uintptr_t)data, size, 0);
}

int sdk_wait(const struct sdk_handler *handlers, uint32_t timeout_ms)
{
	struct rtm_event ev;
	struct sdk_event e;
	int ret;

	ret = rtm_syscall(RTM_CALL_WAIT, (uintptr_t)&ev, sizeof(ev), timeout_ms, 0);
	if (ret < 0)
		return ret;
	/* The kernel's are terminated; this costs nothing, and holds whatever came */
	ev.callback[sizeof(ev.callback) - 1] = '\0';
	e.callback = ev.callback;
#if CONFIG_JANUS_APP_EVENT_DATA_MAX > 0
	ev.user_data[sizeof(ev.user_data) - 1] = '\0';
	e.user_data = ev.user_data;
#else
	e.user_data = "";
#endif
	e.code = ev.code;
	for (const struct sdk_handler *h = handlers; h->name != NULL; h++) {
		if (strcmp(h->name, e.callback) == 0) {
			h->fn(&e);
			return 1;
		}
	}
	sdk_log("no callback ", e.callback);
	return 0;
}

void sdk_run(const struct sdk_handler *handlers)
{
	int ret;

	do {
		ret = sdk_wait(handlers, RTM_FOREVER);
	} while (ret >= 0 || ret == RTM_ETIMEOUT);
	sdk_log("cannot wait for events", "");
	rtm_syscall(RTM_CALL_EXIT, (uintptr_t)ret, 0, 0, 0);
}
