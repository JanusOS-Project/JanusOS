// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Verify a hardware watchdog reset after the first active client stalls.
 */

#include "osal/osal.h"

#include <zephyr/kernel.h>
#include <stdio.h>
#include <stdlib.h>

#define ARMED 0xa4ba7421u
#define LATE  0xdaff2619u

/* QEMU resets the core while preserving the guest's SRAM. */
static __noinit volatile uint32_t stage;

static void missed(void *tid, const char *name)
{
	struct osal_wdog_stats s;

	ARG_UNUSED(name);
	osal_wdog_stats(&s);
	if (tid && stage == ARMED && s.restores && s.timeout_ms == CONFIG_JANUS_WDT_TIMEOUT_MS)
		stage = LATE;
}

static void client(void *arg)
{
	struct osal_wdog_stats s;

	ARG_UNUSED(arg);
	osal_wdog_on_late(missed);
	if (osal_wdog_watch() != OSAL_OK)
		exit(1);
	osal_wdog_idle();
	osal_sleep_ms(2700);
	osal_wdog_stats(&s);
	if (!s.idle_entries || s.timeout_ms != CONFIG_JANUS_WDT_IDLE_TIMEOUT_MS)
		exit(1);
	osal_wdog_feed();
	/* The real CMSDK watchdog must reset the guest during this stall. */
	osal_sleep_ms(3500);
	exit(1);
}

int main(void)
{
	if (stage == LATE) {
		stage = 0;
		printf("0 failure(s)\n");
		exit(0);
	}
	if (stage == ARMED)
		exit(1);
	stage = ARMED;
	osal_kernel_init();
	if (osal_wdog_start() != OSAL_OK || !osal_thread_create("stall", client, NULL, 4096, 10))
		exit(1);
	osal_kernel_start();
	return 1;
}
