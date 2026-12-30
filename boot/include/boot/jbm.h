/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief The JBM beside a program in the flash: the version of the one the watch boots, for
 * JanusOS, which JBM starts and says nothing of itself to. Built with CONFIG_JANUS_BOOT_FTAB.
 */
#ifndef BOOT_JBM_H
#define BOOT_JBM_H

#include "boot/ftab.h"
#include "boot/version.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Find the version in the slot of JBM's that the table in effect runs, A or B, in the
 * places the table at 0x0 is for (boot/layout.h).
 *
 * It is what that slot's own bytes say (boot/version.h), up to the image's end, or nothing: never
 * the other slot's, and nothing from a table the boot loader may not go by. A backup of which a
 * page does not read is such a one, and so is the table at 0x0 then: the boot loader does not look
 * at the ECC, and which of the two it took is not known (ftab_read_effective()).
 *
 * It reads the slot a page at a time until the version is found, some hundred KB, and lets the
 * threads of the caller's priority run after each: for a thread below those a user waits for. The
 * flash is only read. The slots' places are chosen on the way (layout_choose()).
 *
 * @param t       Room for a table, and then for the pages: 11 KB, not for a stack.
 * @param version Set to the version alone, "0.0.2" or "0.0.1-1a2b3c4+debug", or to "".
 *
 * @retval 0        Found.
 * @retval -ENOENT  No table's partition, or the table runs none of JBM's slots.
 * @retval -ENOEXEC The slot holds no JBM: it is empty, or its program is not linked to run where
 *                  JBM's do.
 * @retval -ENODATA A program that says no version.
 * @retval -EBADMSG No table at 0x0: the watch boots nothing by itself.
 * @retval <0       A page of a table or of the slot does not read: the flash's error.
 */
int boot_jbm_version(struct ftab *t, char version[BOOT_VERSION_LEN + 1]);

#ifdef __cplusplus
}
#endif

#endif /* BOOT_JBM_H */
