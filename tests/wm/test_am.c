// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * wm tests: the app manager, on the hello apps. Whether an app's thread runs shows in what it
 * does: it counts a tap sent to it only while it runs, and the test sleeps long enough for an
 * app that runs to have done so.
 */
#include "harness.h"

#include "apps/apps.h"
#include "runtime/abi.h"
#include "wm/app_manager.h"

#include "datacenter/datacenter.h"

#include <string.h>

/* A hello app's state, "<app>/main": its count of taps */
struct count {
	int32_t n;
};

/* Somewhere that is not a row of the app table */
static int s_not_a_row;

static void tap(const struct am_app *a)
{
	struct rtm_event ev = { .callback = "tap", .code = RTM_EVENT_CLICKED };

	CHECK_EQ(dc_publish(am_desc(a)->events, &ev, sizeof(ev)), DC_OK);
}

/*
 * An app's count, once it has had the time to take what was sent to it; -1 if it never published
 * one, which it does first thing when it runs
 */
static int32_t count(const struct am_app *a)
{
	struct count c = { -1 };
	int rc;

	osal_sleep_ms(20);
	rc = dc_read(am_desc(a)->topics[0], &c, sizeof(c));
	CHECK(rc == DC_OK || rc == DC_ENODATA);
	return c.n;
}

void test_am(void)
{
	const struct am_app *h0, *h1, *h2;

	struct apps_desc d = *apps_builtin[0];

	CHECK(apps_lookup(d.name) == apps_builtin[0]);
	CHECK(apps_lookup("missing") == NULL);
	CHECK(apps_resolve(&d, 1) == d.pages);
	d.root_page = "second";
	CHECK(apps_resolve(&d, 1) == &d.pages[1]);
	CHECK(apps_resolve(&d, 0) == d.pages);
	d.flags = APP_NO_ROOT;
	CHECK(!apps_resolve(&d, 1));
	d.home = "missing";
	CHECK(!apps_resolve(&d, 0));
	CHECK_EQ(am_init(NULL, 1), -1);
	CHECK_EQ(am_init(NULL, 0), -1);
	CHECK_EQ(am_init(apps_catalog()->items, apps_catalog()->count), 0);
	CHECK_EQ(am_init(apps_catalog()->items, apps_catalog()->count), -1);
	h0 = am_find("hello0");
	h1 = am_find("hello1");
	h2 = am_find("hello2");
	CHECK(h0 != NULL && h1 != NULL && h2 != NULL);
	if (h0 == NULL || h1 == NULL || h2 == NULL)
		return;
	CHECK(am_find("hello") == NULL);
	CHECK(am_find(NULL) == NULL);
	CHECK(strcmp(am_desc(h0)->name, "hello0") == 0);
	CHECK(am_desc(NULL) == NULL);
	CHECK(am_foreground() == NULL);
	CHECK_EQ(am_state(h0), AM_NOT_RUNNING);
	CHECK_EQ(am_start(NULL), -1);
	/* None in front, as there was none */
	CHECK_EQ(am_set_foreground(NULL), 0);
	CHECK(am_foreground() == NULL);
	CHECK_EQ(am_set_foreground(h0), -1);

	/* Started, and suspended before it ran: the tap waits for it */
	CHECK_EQ(am_start(h0), 0);
	CHECK_EQ(am_state(h0), AM_SUSPENDED);
	tap(h0);
	CHECK_EQ(count(h0), -1);
	CHECK_EQ(am_start(h1), 0);
	CHECK_EQ(am_state(h1), AM_SUSPENDED);
	/* Started already: as it was */
	CHECK_EQ(am_start(h0), 0);
	CHECK_EQ(am_state(h0), AM_SUSPENDED);

	/* In front: it runs, and takes the tap that waited */
	CHECK_EQ(am_set_foreground(h0), 0);
	CHECK(am_foreground() == h0);
	CHECK_EQ(am_state(h0), AM_FOREGROUND);
	CHECK_EQ(count(h0), 1);

	/* Another in front: the one before is suspended */
	CHECK_EQ(am_set_foreground(h1), 0);
	CHECK(am_foreground() == h1);
	CHECK_EQ(am_state(h1), AM_FOREGROUND);
	CHECK_EQ(am_state(h0), AM_SUSPENDED);
	tap(h0);
	tap(h1);
	CHECK_EQ(count(h0), 1);
	CHECK_EQ(count(h1), 1);

	/* In front already: nothing changes */
	CHECK_EQ(am_set_foreground(h1), 0);
	CHECK_EQ(am_state(h1), AM_FOREGROUND);
	CHECK_EQ(am_state(h0), AM_SUSPENDED);
	/* Not started: it cannot be, and the one in front stays */
	CHECK_EQ(am_set_foreground(h2), -1);
	CHECK(am_foreground() == h1);
	CHECK_EQ(am_state(h2), AM_NOT_RUNNING);

	/* Back: the tap that waited is taken */
	CHECK_EQ(am_set_foreground(h0), 0);
	CHECK_EQ(am_state(h1), AM_SUSPENDED);
	CHECK_EQ(count(h0), 2);

	/*
	 * None in front, as with a system page in the middle: the one that was is suspended. No
	 * tap is sent, so that the root's test finds hello0's count as it is here
	 */
	CHECK_EQ(am_set_foreground(NULL), 0);
	CHECK(am_foreground() == NULL);
	CHECK_EQ(am_state(h0), AM_SUSPENDED);
	CHECK_EQ(am_state(h1), AM_SUSPENDED);
	CHECK_EQ(am_set_foreground(NULL), 0);
	CHECK(am_foreground() == NULL);
	/* A row not of the table is not taken for none */
	CHECK_EQ(am_set_foreground((const struct am_app *)&s_not_a_row), -1);
	CHECK(am_foreground() == NULL);
}
