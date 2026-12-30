// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Report the test status to QEMU through semihosting or over the watch console.
 * Zephyr's own _exit() just spins.
 */
#include <zephyr/kernel.h>

#include <stdio.h>

#if defined(CONFIG_SEMIHOST)
#include <zephyr/arch/common/semihost.h>

#define SYS_EXIT		    0x18
#define ADP_STOPPED_APPLICATIONEXIT 0x20026
#define ADP_STOPPED_RUNTIMEERROR    0x20023
#endif

/* The C library's, which its headers do not all declare */
void _exit(int status);

void _exit(int status)
{
#if defined(CONFIG_SEMIHOST)
	/* On 32-bit ARM SYS_EXIT takes the reason itself; QEMU exits 0 only for this one */
	semihost_exec(SYS_EXIT, (void *)(uintptr_t)(status == 0 ? ADP_STOPPED_APPLICATIONEXIT :
								  ADP_STOPPED_RUNTIMEERROR));
#else
	printf("exit: status %d\n", status);
#endif
	for (;;)
		k_cpu_idle();
}
