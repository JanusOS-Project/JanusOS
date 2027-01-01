/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief The panel ICs' registers, as they are, for a developer's command line (shell).
 *
 * A read or write over the LCDC in single-line mode: QSPI_READ_REG or QSPI_WRITE_REG, then
 * addr's 24 bits, then len bytes. The ILI8688F and the SH8603 take their command in addr's middle
 * byte (0xda00 for 0xda), the FT2308 its 16-bit command in addr's low bytes (0xda00 too). Nothing
 * else is done: the panel is left as the bytes leave it.
 */
#ifndef DRIVERS_PANEL_RAW_H
#define DRIVERS_PANEL_RAW_H

#include <zephyr/device.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/**
 * @brief Read or write a panel IC's register, under its driver's lock.
 *
 * @param dev  The panel IC's device.
 * @param read true to read, false to write.
 * @param addr The register's address, as the IC's commands carry it.
 * @param buf  The bytes read or written.
 * @param len  How many.
 *
 * @retval 0       Done.
 * @retval -EAGAIN The driver has not been started (zephyr,deferred-init).
 * @retval <0      The bus's error.
 */
int ili8688f_raw(const struct device *dev, bool read, uint32_t addr, uint8_t *buf, size_t len);
/**
 * @brief Read or write a panel IC's register, under its driver's lock, as ili8688f_raw() does.
 *
 * @param dev  The panel IC's device.
 * @param read true to read, false to write.
 * @param addr The register's address, as the IC's commands carry it.
 * @param buf  The bytes read or written.
 * @param len  How many.
 *
 * @return As ili8688f_raw().
 */
int ft2308_raw(const struct device *dev, bool read, uint32_t addr, uint8_t *buf, size_t len);
/**
 * @brief Read or write a panel IC's register, under its driver's lock, as ili8688f_raw() does.
 *
 * After an init that failed, too, whatever IC answered: the panel keeps its supplies then. A write
 * of no bytes sends the one 0 that the IC's commands without parameters have.
 *
 * @param dev  The panel IC's device.
 * @param read true to read, false to write.
 * @param addr The register's address, as the IC's commands carry it.
 * @param buf  The bytes read or written.
 * @param len  How many.
 *
 * @retval 0          Done.
 * @retval -EAGAIN    The driver has not been started (zephyr,deferred-init).
 * @retval -EHOSTDOWN The panel has no power.
 * @retval <0         The bus's error.
 */
int sh8603_raw(const struct device *dev, bool read, uint32_t addr, uint8_t *buf, size_t len);

#endif /* DRIVERS_PANEL_RAW_H */
