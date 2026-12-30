/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief The backup of the whole flash, which the phone's web page reads before anything is
 * written.
 */
#ifndef JBM_BACKUP_H
#define JBM_BACKUP_H

#include "dfu/dfu.h"

#include <stdbool.h>
#include <stdint.h>

/**
 * @brief Whether the flash can be backed up at all: a raw NAND to read it through, of a known size.
 *
 * @return true if it can.
 */
bool backup_possible(void);

/**
 * @brief Make the whole flash ready for the web page to read, page by page, telling progress how
 *        far it is: it reads what it wants. Reads only. Offering it on the link, backup_offered(),
 *        is the caller's: jobs do not touch the link.
 *
 * @param progress Told how far it is; may be NULL.
 *
 * @return 0, or a negative errno.
 */
int backup_offer(void (*progress)(uint32_t done, uint32_t total, void *user));

/**
 * @brief Wait up to ms for the backup offered to end.
 *
 * @param ms How long, in ms.
 *
 * @return 0 once the page says it has every page; -EAGAIN if it is not over yet; another negative
 *         errno it ended with.
 */
int backup_wait(uint32_t ms);

/**
 * @brief The backup offered taken back, the user gone to the menu; telling the page is the
 * caller's.
 */
void backup_withdraw(void);

/**
 * @brief The backup offered to the web page, while one is: for the simulator's stand-in of the
 * page.
 *
 * @return The backup, or NULL while none is offered.
 */
const struct dfu_backup *backup_offered(void);

#endif /* JBM_BACKUP_H */
