// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Runtime tests: the ABI. Apps already built depend on every number here, so this group holds
 * them to what was released: a change that renumbers a call, or reuses one, fails here. Adding
 * a call means adding a line, and, once released, raising RTM_ABI_VERSION.
 */
#include "harness.h"

#include "runtime/abi.h"

#include <stddef.h>

void test_abi(void)
{
	CHECK_EQ(RTM_ABI_VERSION, 1);

	CHECK_EQ(RTM_CALL_VERSION, 0);
	CHECK_EQ(RTM_CALL_EXIT, 1);
	CHECK_EQ(RTM_CALL_LOG, 2);
	CHECK_EQ(RTM_CALL_PUBLISH, 3);
	CHECK_EQ(RTM_CALL_WAIT, 4);
	CHECK_EQ(RTM_LOG_MAX, 120);

	/* The event apps get, at the default sizes of its strings */
	CHECK_EQ(CONFIG_JANUS_APP_EVENT_NAME_MAX, 24);
	CHECK_EQ(CONFIG_JANUS_APP_EVENT_DATA_MAX, 24);
	CHECK_EQ(sizeof(struct rtm_event), 52);
	CHECK_EQ(offsetof(struct rtm_event, callback), 0);
	CHECK_EQ(offsetof(struct rtm_event, user_data), 24);
	CHECK_EQ(offsetof(struct rtm_event, code), 48);
	CHECK_EQ(RTM_EVENT_CLICKED, 0);
	CHECK_EQ(RTM_EVENT_PRESSED, 1);
	CHECK_EQ(RTM_EVENT_RELEASED, 2);
	CHECK_EQ(RTM_EVENT_LONG_PRESSED, 3);
	CHECK_EQ(RTM_EVENT_VALUE_CHANGED, 4);

	CHECK_EQ(RTM_OK, 0);
	CHECK_EQ(RTM_ERROR, -1);
	CHECK_EQ(RTM_ETIMEOUT, -2);
	CHECK_EQ(RTM_ENOMEM, -3);
	CHECK_EQ(RTM_EINVAL, -4);
	CHECK_EQ(RTM_EFULL, -5);
	CHECK_EQ(RTM_ENOSYS, -6);
	CHECK_EQ(RTM_EFAULT, -7);
}
