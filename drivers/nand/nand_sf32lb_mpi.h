/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * MPI2's registers and the SPI NAND commands, as the raw NAND's driver (nand_sf32lb_mpi.c) and
 * its early operations (nand_sf32lb_early.c) both send them. With <register.h> first.
 */
#ifndef NAND_SF32LB_MPI_H
#define NAND_SF32LB_MPI_H

#include <zephyr/sys/util.h>

#include <stddef.h>

#define MPI_CR	   offsetof(MPI_TypeDef, CR)
#define MPI_DR	   offsetof(MPI_TypeDef, DR)
#define MPI_DCR	   offsetof(MPI_TypeDef, DCR)
#define MPI_PSCLR  offsetof(MPI_TypeDef, PSCLR)
#define MPI_SR	   offsetof(MPI_TypeDef, SR)
#define MPI_SCR	   offsetof(MPI_TypeDef, SCR)
#define MPI_CMDR1  offsetof(MPI_TypeDef, CMDR1)
#define MPI_AR1	   offsetof(MPI_TypeDef, AR1)
#define MPI_ABR1   offsetof(MPI_TypeDef, ABR1)
#define MPI_DLR1   offsetof(MPI_TypeDef, DLR1)
#define MPI_CCR1   offsetof(MPI_TypeDef, CCR1)
#define MPI_HCMDR  offsetof(MPI_TypeDef, HCMDR)
#define MPI_HRABR  offsetof(MPI_TypeDef, HRABR)
#define MPI_HRCCR  offsetof(MPI_TypeDef, HRCCR)
#define MPI_MISCR  offsetof(MPI_TypeDef, MISCR)
#define MPI_CIR	   offsetof(MPI_TypeDef, CIR)
#define MPI_TIMR   offsetof(MPI_TypeDef, TIMR)
#define MPI_FIFOCR offsetof(MPI_TypeDef, FIFOCR)

/* A command's phases in CCR1: lines (1, or 3 for four), sizes less one, dummy cycles */
#define CCR(im, adm, ads, dc, dm, write)                                                 \
	(FIELD_PREP(MPI_CCR1_IMODE_Msk, (im)) | FIELD_PREP(MPI_CCR1_ADMODE_Msk, (adm)) | \
	 FIELD_PREP(MPI_CCR1_ADSIZE_Msk, (ads)) | FIELD_PREP(MPI_CCR1_DCYC_Msk, (dc)) |  \
	 FIELD_PREP(MPI_CCR1_DMODE_Msk, (dm)) | ((write) ? MPI_CCR1_FMODE : 0U))

/* The commands, as hal_sifli's nand_table.c has them for every chip, all on one line */
#define CMD_RESET		0xffU
#define CMD_READ_ID		0x9fU
#define CMD_GET_FEATURE		0x0fU
#define CMD_SET_FEATURE		0x1fU
#define CMD_PAGE_READ		0x13U
#define CMD_WRITE_ENABLE	0x06U
#define CMD_PROGRAM_LOAD	0x32U
#define CMD_PROGRAM_LOAD_RANDOM 0x34U
#define CMD_PROGRAM_EXECUTE	0x10U
#define CMD_BLOCK_ERASE		0xd8U

#define CCR_RESET	CCR(1, 0, 0, 0, 0, false)
#define CCR_GET_FEATURE CCR(1, 1, 0, 0, 1, false)
#define CCR_SET_FEATURE CCR(1, 1, 0, 0, 1, true)
/*
 * The row, the page counted over the chip, in three bytes: PAGE READ, PROGRAM EXECUTE, BLOCK ERASE
 */
#define CCR_PAGE_READ	 CCR(1, 1, 2, 0, 0, false)
#define CCR_ROW		 CCR_PAGE_READ
#define CCR_WRITE_ENABLE CCR(1, 0, 0, 0, 0, false)
/* A load of the cache: the column in two bytes, the data on four lines, as hal_sifli's QPLD */
#define CCR_PROGRAM_LOAD CCR(1, 1, 1, 0, 3, true)
/* On one line, as every SPI NAND takes it: of a chip not known, whose quad mode is not set */
#define CCR_PROGRAM_LOAD_X1	   CCR(1, 1, 1, 0, 1, true)
#define CMD_PROGRAM_LOAD_X1	   0x02U
#define CMD_PROGRAM_LOAD_RANDOM_X1 0x84U

/* The status register's bits, the same on every chip (its address is the chip's) */
#define STATUS_OIP    BIT(0)
#define STATUS_E_FAIL BIT(2)
#define STATUS_P_FAIL BIT(3)

/*
 * The chip's cache, as MPI2's window shows it: the window's size, and where it is on the system
 * bus, the code bus's 0x50000000 higher
 */
#define WINDOW_SIZE 0x2000U
#define SBUS_OFFSET 0x50000000U

/* MPI2's FIFO, which a load of the cache goes through */
#define FIFO_SIZE 64U

#endif /* NAND_SF32LB_MPI_H */
