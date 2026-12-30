// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * OSAL backend for Zephyr: a fatal error, see osal/zephyr.h. osal's k_sys_fatal_error_handler()
 * takes the place of Zephyr's, which stops the system on every fault, once this file is in the
 * image: anything that registers with it brings it there. A fault the runtime contains, of an
 * app thread in its own code, ends that thread, as Zephyr does when the handler returns; any
 * other is recorded, then stops the system, or resets it with CONFIG_RESET_ON_FATAL_ERROR, as
 * Zephyr's own handler does.
 */
#include "internal.h"

#include "osal/zephyr.h"

#include <zephyr/fatal.h>
#include <zephyr/logging/log_ctrl.h>
#include <zephyr/sys/reboot.h>

static bool (*s_contain)(unsigned int reason, const void *esf);
static void (*s_record)(unsigned int reason, const void *esf);

void osal_zephyr_on_fault(bool (*contain)(unsigned int reason, const void *esf))
{
	s_contain = contain;
}

void osal_zephyr_on_fatal(void (*record)(unsigned int reason, const void *esf))
{
	s_record = record;
}

void k_sys_fatal_error_handler(unsigned int reason, const struct arch_esf *esf)
{
	if (s_contain != NULL && s_contain(reason, esf))
		return;
	if (s_record != NULL)
		s_record(reason, esf);
	LOG_PANIC();
	if (IS_ENABLED(CONFIG_RESET_ON_FATAL_ERROR))
		sys_reboot(SYS_REBOOT_WARM);
	k_fatal_halt(reason);
}
