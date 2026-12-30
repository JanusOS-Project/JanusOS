/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Stands in for hal_sifli's mpi.h, the MPI controller's registers, beside register.h here:
 * nand_table.c only needs the names of the types bf0_hal_mpi.h's handles point to.
 */
#ifndef DRIVERS_FLASH_SIFLI_SHIM_MPI_H
#define DRIVERS_FLASH_SIFLI_SHIM_MPI_H

struct dma_config;
struct nand_bbm_mpi_regs;
struct nand_bbm_dma_handle;

typedef struct nand_bbm_mpi_regs MPI_TypeDef;
typedef struct nand_bbm_dma_handle DMA_HandleTypeDef;

#endif /* DRIVERS_FLASH_SIFLI_SHIM_MPI_H */
