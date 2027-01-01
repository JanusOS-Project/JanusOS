// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * CONFIG_JANUS_RAM_TEST_FAULT: a RAM image that fails on purpose, to see on a watch that each way
 * it can ends in JBM (docs/development/ram-image.md, "Without a hand on the watch").
 */
#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/watchdog.h>
#include <zephyr/init.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/util.h>

#include <errno.h>

LOG_MODULE_DECLARE(main, CONFIG_JANUS_MAIN_LOG_LEVEL);

#ifdef CONFIG_JANUS_RAM_TEST_FAULT_NO_RADIO
/* In bt_enable()'s place (main/CMakeLists.txt): the controller does not answer */
int __wrap_bt_enable(void (*ready)(int err));

int __wrap_bt_enable(void (*ready)(int err))
{
	ARG_UNUSED(ready);
	LOG_WRN("TEST: no radio");
	return -ETIMEDOUT;
}
#else
#define STACK_SIZE 1024
#define FEED_MS	   100

/*
 * Above every other thread, which none of them gets a turn from. Once main() has set the watchdog
 * up it is fed as well: a hang that the watchdog does not see, for the lease to end
 */
static void hang(void)
{
	for (;;) {
#if DT_NODE_HAS_STATUS_OKAY(DT_ALIAS(watchdog0))
		if (CONFIG_JANUS_RAM_TEST_FAULT_S > 0)
			(void)wdt_feed(DEVICE_DT_GET(DT_ALIAS(watchdog0)), 0);
#endif
		k_busy_wait(FEED_MS * USEC_PER_MSEC);
	}
}

static void fail(void *p1, void *p2, void *p3)
{
	ARG_UNUSED(p1);
	ARG_UNUSED(p2);
	ARG_UNUSED(p3);
	if (IS_ENABLED(CONFIG_JANUS_RAM_TEST_FAULT_CRASH)) {
		LOG_WRN("TEST: crashing");
		k_panic();
	}
	if (IS_ENABLED(CONFIG_JANUS_RAM_TEST_FAULT_HANG)) {
		LOG_WRN("TEST: hanging, with interrupts");
		hang();
	}
	LOG_WRN("TEST: hanging, interrupts locked");
	(void)irq_lock();
	for (;;)
		arch_nop();
}

static K_THREAD_STACK_DEFINE(s_stack, STACK_SIZE);
static struct k_thread s_thread;

static int fault_start(void)
{
	k_thread_create(&s_thread, s_stack, K_THREAD_STACK_SIZEOF(s_stack), fail, NULL, NULL, NULL,
			K_HIGHEST_THREAD_PRIO, 0, K_SECONDS(CONFIG_JANUS_RAM_TEST_FAULT_S));
	k_thread_name_set(&s_thread, "fault");
	return 0;
}

/* After the drivers, and after the lease has asked for JBM's menu: with 0 s it fails right here */
SYS_INIT(fault_start, APPLICATION, 99);
#endif
