/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Stands in for hal_sifli's register.h, the SF32LB52x register map, when sifli_bbm.c,
 * nand_table.c and what reads it (drivers/nand/) are built for a board that is not a SiFli one:
 * none touches a register, but their headers include it.
 */
#ifndef DRIVERS_FLASH_SIFLI_SHIM_REGISTER_H
#define DRIVERS_FLASH_SIFLI_SHIM_REGISTER_H

#include <stdint.h>

#endif /* DRIVERS_FLASH_SIFLI_SHIM_REGISTER_H */
