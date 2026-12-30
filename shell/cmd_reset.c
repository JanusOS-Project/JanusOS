// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * "reset": the board restarted, cold, a moment after the command returns, so that its answer
 * is out on the link first.
 */
#include <zephyr/kernel.h>
#include <zephyr/shell/shell.h>
#include <zephyr/sys/reboot.h>

/* Time for the answer to go out */
#define RESET_DELAY_MS 300

static void reset_now(struct k_work *w)
{
	ARG_UNUSED(w);
	sys_reboot(SYS_REBOOT_COLD);
}

static K_WORK_DELAYABLE_DEFINE(s_reset, reset_now);

static int cmd_reset(const struct shell *sh, size_t argc, char **argv)
{
	ARG_UNUSED(argc);
	ARG_UNUSED(argv);
	shell_print(sh, "resetting in %u ms", RESET_DELAY_MS);
	k_work_schedule(&s_reset, K_MSEC(RESET_DELAY_MS));
	return 0;
}

SHELL_CMD_REGISTER(reset, NULL, "Restart the board, cold", cmd_reset);
