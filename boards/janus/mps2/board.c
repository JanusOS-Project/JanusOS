// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * mps2/an521/cpu0/janus as the watch: powered off, QEMU ends, with status 0, as a run ends that
 * the test running it goes on from. A restart is the Cortex-M33's, which QEMU plays.
 */
#include <zephyr/arch/common/semihost.h>
#include <zephyr/logging/log.h>
#include <zephyr/logging/log_ctrl.h>
#include <zephyr/sys/poweroff.h>

#include <stdint.h>

LOG_MODULE_REGISTER(board, CONFIG_JANUS_BOARD_LOG_LEVEL);

/* Semihosting's SYS_EXIT_EXTENDED: the reason and the status */
#define SYS_EXIT_EXTENDED	    0x20
#define ADP_STOPPED_APPLICATIONEXIT 0x20026

void z_sys_poweroff(void)
{
	static uintptr_t block[2] = { ADP_STOPPED_APPLICATIONEXIT, 0 };

	LOG_INF("power off");
	LOG_PANIC();
	semihost_exec(SYS_EXIT_EXTENDED, block);
	for (;;) {
	}
}
