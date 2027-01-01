// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The board's side of Zephyr's power management, which QEMU has none of: the processor is asked for
 * a sleep each time it has nothing to do, which is counted, and gets none.
 */
#include "sleep.h"

#include <zephyr/fff.h>
#include <zephyr/pm/pm.h>
#include <zephyr/pm/policy.h>

/* The fake regulator's */
DEFINE_FFF_GLOBALS;

void pm_state_set(enum pm_state state, uint8_t id);
void pm_state_exit_post_ops(enum pm_state state, uint8_t id);

volatile unsigned int sleeps;

const struct pm_state_info *pm_policy_next_state(uint8_t cpu, int32_t ticks)
{
	ARG_UNUSED(cpu);
	ARG_UNUSED(ticks);
	sleeps++;
	return NULL;
}

void pm_state_set(enum pm_state state, uint8_t id)
{
	ARG_UNUSED(state);
	ARG_UNUSED(id);
}

void pm_state_exit_post_ops(enum pm_state state, uint8_t id)
{
	ARG_UNUSED(state);
	ARG_UNUSED(id);
}
