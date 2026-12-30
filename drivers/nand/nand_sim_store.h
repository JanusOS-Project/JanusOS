/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Where the fake NAND keeps its file (sim_nand_file.h): bytes of the host's file, read and
 * written through QEMU semihosting. Create a new file if the host did not prepare one.
 */
#ifndef DRIVERS_NAND_SIM_NAND_STORE_H
#define DRIVERS_NAND_SIM_NAND_STORE_H

#include "janus/drivers/nand.h"
#include "janus/drivers/sim_nand_file.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * Open the file, made empty if it is missing; 0, or a negative errno having said why. Once: called
 * again, it is open already
 */
int sim_nand_store_open(void);

/* The file's size in bytes, or -1 */
long long sim_nand_store_size(void);

/* len bytes at off, all of them; 0, or -EIO */
int sim_nand_store_read(uint64_t off, void *buf, size_t len);
int sim_nand_store_write(uint64_t off, const void *buf, size_t len);

#endif /* DRIVERS_NAND_SIM_NAND_STORE_H */
