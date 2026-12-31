/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * In front of the I2C driver: its registers are the test's (main.c), which does at once what the
 * unit would. RAM alone would neither clock the bus nor clear a status that is written back.
 */

#ifndef JANUS_TEST_I2C_ACCESS_H
#define JANUS_TEST_I2C_ACCESS_H

#include <zephyr/arch/cpu.h>
#include <zephyr/sys/sys_io.h>
#include <zephyr/sys/util.h>

#include <stdint.h>

uint32_t unit_read(uintptr_t address);
void unit_write(uint32_t value, uintptr_t address);

#define sys_read32(address)	      unit_read(address)
#define sys_write32(value, address)   unit_write(value, address)
#define sys_read8(address)	      ((uint8_t)unit_read(address))
#define sys_write8(value, address)    unit_write(value, address)
#define sys_test_bit(address, bit)    (unit_read(address) & BIT(bit))
#define sys_set_bits(address, mask)   unit_write(unit_read(address) | (mask), address)
#define sys_clear_bits(address, mask) unit_write(unit_read(address) & ~(mask), address)
#define sys_set_bit(address, bit)     sys_set_bits(address, BIT(bit))
#define sys_clear_bit(address, bit)   sys_clear_bits(address, BIT(bit))

#endif
