// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The reboot's backend, see reboot_hw.h.
 */
#include "system/reboot_hw.h"

#include <zephyr/sys/reboot.h>

_Noreturn void reboot_hw_now(void)
{
	sys_reboot(SYS_REBOOT_WARM);
}
