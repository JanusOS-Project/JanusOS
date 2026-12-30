// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * "mem": how the memory is used, the heap, the kernel's heap and each thread's stack
 * (osal_mem_report()), and LVGL's pool where there is LVGL.
 */
#include "osal/mem.h"

#include <zephyr/shell/shell.h>

#ifdef CONFIG_LVGL
#include "lvgl.h"
#endif

static void line(const char *text, void *user)
{
	shell_print(user, "%s", text);
}

static int cmd_mem(const struct shell *sh, size_t argc, char **argv)
{
	ARG_UNUSED(argc);
	ARG_UNUSED(argv);
	osal_mem_report(line, (void *)sh);
#ifdef CONFIG_LVGL
	lv_mem_monitor_t m;

	lv_mem_monitor(&m);
	shell_print(sh, "lvgl: %u of %u bytes used, %u at most, %u%% fragmented",
		    (unsigned int)(m.total_size - m.free_size), (unsigned int)m.total_size,
		    (unsigned int)m.max_used, (unsigned int)m.frag_pct);
#endif
	return 0;
}

SHELL_CMD_REGISTER(mem, NULL, "How the memory is used: heaps, stacks, LVGL's pool", cmd_mem);
