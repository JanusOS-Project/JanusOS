/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * A made-up NAND for the backup test, the same as tools/webota/test/model.mjs has: 3 blocks of
 * 4 pages of 2048 bytes and 64 spare bytes, filled with a pattern. Block 1 is marked bad; page
 * 5 reads with 2 bits corrected, page 9 with more than the ECC corrects, page 10 not at all.
 */
#ifndef TESTS_DFU_NAND_H
#define TESTS_DFU_NAND_H

#include "dfu/dfu.h"

#define NAND_PAGES (3 * 4)

extern const struct dfu_backup nand_backup;
/* What the backup's callbacks were given */
extern unsigned int nand_ends;
extern int nand_status;
extern uint32_t nand_progress, nand_progress_total;

void nand_reset(void);

#endif /* TESTS_DFU_NAND_H */
