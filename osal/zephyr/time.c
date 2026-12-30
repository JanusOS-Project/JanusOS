// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * OSAL backend for Zephyr: sleeping and the time.
 */
#include "internal.h"

void osal_sleep_ms(uint32_t ms)
{
	if (ms == 0)
		k_yield();
	else
		k_sleep(osalz_timeout(ms));
}

uint32_t osal_time_ms(void)
{
	return k_uptime_get_32();
}
