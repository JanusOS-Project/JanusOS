// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * A hello app's code, in user mode: it counts the taps on its page's button and publishes the
 * count, which its pages show. Built once per app, as <app>_run, JANUS_APP_NAME being the app.
 */
#include "hello.h"

#include "sdk/sdk.h"

#define RUN_(app) app##_run
#define RUN(app)  RUN_(app)

/* In the app's memory, as all of this library's variables */
static int32_t s_count;

static void publish(void)
{
	struct hello_main m = { .count = s_count };

	sdk_publish("main", &m, sizeof(m));
}

static void on_tap(const struct sdk_event *e)
{
	(void)e;
	s_count++;
	publish();
}

static const struct sdk_handler s_handlers[] = {
	{ "tap", on_tap },
	{ NULL, NULL },
};

void RUN(JANUS_APP_NAME)(void *arg)
{
	(void)arg;
	/* Static storage belongs to this built-in app across domain restarts. */
	s_count = 0;
	publish();
	sdk_run(s_handlers);
}
