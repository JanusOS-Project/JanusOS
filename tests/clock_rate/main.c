// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Exercise the Cortex-M timer driver's rate-change hook with IRQs
 * locked. Restore the emulated hardware rate before sleeping again.
 * And read its clock while SysTick wraps at every possible moment.
 */

#include <zephyr/drivers/timer/system_timer.h>
#include <zephyr/drivers/timer/system_timer_lpm.h>
#include <zephyr/kernel.h>
#include <zephyr/pm/pm.h>
#include <zephyr/pm/policy.h>

#include <stdio.h>
#include <stdlib.h>

BUILD_ASSERT(IS_ENABLED(CONFIG_CORTEX_M_SYSTICK));

/* This board has no sleep hardware. Drive one timer handoff directly
 * and leave normal idle scheduling to QEMU. */
const struct pm_state_info *pm_policy_next_state(uint8_t cpu, int32_t ticks)
{
	ARG_UNUSED(cpu);
	ARG_UNUSED(ticks);
	return NULL;
}

void pm_state_set(enum pm_state state, uint8_t substate_id)
{
	ARG_UNUSED(state);
	ARG_UNUSED(substate_id);
}

void pm_state_exit_post_ops(enum pm_state state, uint8_t substate_id)
{
	ARG_UNUSED(state);
	ARG_UNUSED(substate_id);
}

void z_sys_clock_lpm_enter(uint64_t max_lpm_time_us)
{
	ARG_UNUSED(max_lpm_time_us);
}

uint64_t z_sys_clock_lpm_exit(void)
{
	return 0;
}

static bool stopped_counter(uint32_t rate)
{
	unsigned int key = irq_lock();
	uint32_t before, stopped, after;
	k_spinlock_key_t lock;

	k_busy_wait(400);
	before = k_cycle_get_32();
	lock = sys_clock_lock();
	sys_clock_idle_enter(1);
	sys_clock_unlock(lock);
	stopped = k_cycle_get_32();
	sys_clock_idle_exit();
	after = k_cycle_get_32();
	irq_unlock(key);
	return stopped - before < rate / 10000 && after - stopped < rate / 10000;
}

static bool continuous(uint32_t rate)
{
	unsigned int key = irq_lock();
	int64_t before = k_uptime_get();
	int64_t slower, after;

	z_sys_clock_hw_cycles_per_sec_update(rate / 5);
	slower = k_uptime_get();
	z_sys_clock_hw_cycles_per_sec_update(rate);
	after = k_uptime_get();
	irq_unlock(key);
	return slower >= before && after >= slower && after - before < 5;
}

/* Interrupts can be masked for longer than the shortest reload, and QEMU's host can take the CPU
 * away anywhere. SysTick then wraps again before the first wrap is counted. That may cost time, but
 * a clock that goes back below the last tick announced is 2^32 cycles ahead to the kernel. Move the
 * second wrap over a read of the clock, a few instructions at a time: 10000 of them are a period.
 */
static bool never_back(uint32_t rate)
{
	uint32_t backward = 0;

	for (uint32_t wait = 0; wait < 5000; wait++) {
		unsigned int key = irq_lock();
		k_spinlock_key_t lock = sys_clock_lock();
		uint32_t first, second;

		sys_clock_set_timeout(0, false);
		sys_clock_unlock(lock);
		k_busy_wait(10);
		for (uint32_t i = 0; i < wait; i++)
			__NOP();
		first = k_cycle_get_32();
		second = k_cycle_get_32();
		backward += second - first > rate;
		irq_unlock(key);
	}
	if (backward != 0)
		printf("the clock went back %u times\n", backward);
	return backward == 0;
}

int main(void)
{
	uint32_t rate = sys_clock_hw_cycles_per_sec();
	int failures = !continuous(rate);

	if (!stopped_counter(rate))
		failures++;

	/* QEMU advances virtual time between interrupts. Cross the first
	 * 32-bit cycle wrap, including one extra second of active time. */
	k_sleep(K_SECONDS(UINT32_MAX / rate + 2));
	if (!continuous(rate))
		failures++;
	if (!never_back(rate))
		failures++;
	printf("%d failure(s)\n", failures);
	exit(failures != 0);
}
