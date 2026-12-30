// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Cortex-M calls the exit hook with interrupts still masked. VECTPENDING
 * gives the highest priority pending exception, not every asserted source.
 */
#include "osal/irq.h"
#include "osal/thread.h"
#include "trace/power.h"
#include "trace/usage.h"

#include <zephyr/kernel.h>
#include <zephyr/sys/cpu_load.h>
#include <zephyr/tracing/tracing.h>
#include <cmsis_core.h>

static uint32_t start;

#ifdef CONFIG_JANUS_USAGE
/* The idle policy looks for the deadline's thread itself, where there is one to ask */
static void name_deadline(void)
{
	uint64_t us = 0;
	const char *thread;

	if (IS_ENABLED(CONFIG_PM))
		return;
	thread = osal_thread_waiting(&us);
	usage_deadline(thread, us);
}

static void name_waker(uint32_t vector)
{
	const char *device = vector >= 16 ? osal_irq_device(vector - 16) : NULL;

	if (vector == SysTick_IRQn + 16)
		usage_woken(USAGE_BY_TICK, NULL);
	else if (device != NULL)
		usage_woken(USAGE_BY_DEVICE, device);
}
#else
#define name_deadline()	   ((void)0)
#define name_waker(vector) ((void)0)
#endif

void sys_trace_idle(void)
{
	name_deadline();
	start = k_cycle_get_32();
	if (IS_ENABLED(CONFIG_CPU_LOAD_BACKEND_IDLE_HOOK))
		cpu_load_on_enter_idle();
}

void sys_trace_idle_exit(void)
{
	uint32_t cycles = k_cycle_get_32() - start;
	uint32_t vector = (SCB->ICSR & SCB_ICSR_VECTPENDING_Msk) >> SCB_ICSR_VECTPENDING_Pos;

	if (IS_ENABLED(CONFIG_CPU_LOAD_BACKEND_IDLE_HOOK))
		cpu_load_on_exit_idle();
	name_waker(vector);
	pmon_residency(PMON_IDLE, k_cyc_to_us_floor64(cycles), vector);
}
