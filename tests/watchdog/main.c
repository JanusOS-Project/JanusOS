// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Observe the real supervisor's late hook before the QEMU reboot path.
 */
#include "osal/osal.h"
#if CONFIG_JANUS_WDT_IDLE_TIMEOUT_MS > 0
#include "device.h"
#endif

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t since;
static bool armed;

static void missed(void *tid, const char *name)
{
	uint32_t elapsed = osal_time_ms() - since;
	bool ok = armed && tid && !strcmp(name, "client") && elapsed > 40 && elapsed < 60;

	printf("%d failure(s)\n", !ok);
	exit(!ok);
}

static void client(void *unused)
{
	(void)unused;
	osal_wdog_on_late(missed);
	if (osal_wdog_watch())
		exit(1);
	for (unsigned i = 0; i < 4; ++i) {
		osal_sleep_ms(170);
		osal_wdog_feed();
	}
#if CONFIG_JANUS_WDT_IDLE_TIMEOUT_MS > 0
	test_idle_device();
#else
	osal_wdog_idle();
	osal_sleep_ms(520);
#endif
	osal_wdog_wait(420);
	osal_sleep_ms(350);
	since = osal_time_ms();
	armed = true;
	osal_wdog_wait(40);
	osal_sleep_ms(500);
	exit(1);
}

int main(void)
{
	osal_kernel_init();
	if (osal_wdog_start() || !osal_thread_create("client", client, NULL, 4096, 10))
		return 1;
	osal_kernel_start();
	return 1;
}
