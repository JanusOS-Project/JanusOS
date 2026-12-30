// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * hal_sifli's sifli_bbm.c, the firmware's, with our patch to it (zephyr/patches/hal_sifli/), built
 * for the host: sysflash_bbm.c runs it over the flash file, so that the table it makes there is the
 * one the firmware's would make. The wrapper provides HAL_ASSERT from bbm_assert.h.
 */
#include "../../drivers/flash/bbm_assert.h"
#include "sysflash_bbm.h"

#include <sifli_bbm.c>

/*
 * sif_bbm_init() starts once a program, and keeps its table in its globals from then on; the
 * bridge prepares the flash file each time it starts QEMU, the firmware having swapped blocks
 * since, so the table is read again each time
 */
void sysflash_bbm_forget(void)
{
	gbbm_init_flag = 0;
}
