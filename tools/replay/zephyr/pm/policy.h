/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The host never sleeps: see replay_tool.c.
 */
#ifndef REPLAY_ZEPHYR_POLICY_H
#define REPLAY_ZEPHYR_POLICY_H

#include <stdint.h>

struct pm_policy_latency_request {
	uint32_t us;
};

static inline void pm_policy_latency_request_add(struct pm_policy_latency_request *req, uint32_t us)
{
	req->us = us;
}

static inline void pm_policy_latency_request_remove(struct pm_policy_latency_request *req)
{
	(void)req;
}

#endif
