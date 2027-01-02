/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief The emulated BD1688 (drivers/sensor/emul_bd1688.c), an hk,bd1688 on Zephyr's emulated I2C
 * bus: the light it sees set, transfers made to fail, and what was done to it counted.
 */
#ifndef DRIVERS_EMUL_BD1688_H
#define DRIVERS_EMUL_BD1688_H

#include <zephyr/drivers/emul.h>

#include <stdbool.h>
#include <stdint.h>

/** What becomes of a transfer that is to fail. */
enum emul_bd1688_fault {
	/** The chip never heard it. */
	EMUL_BD1688_LOST,
	/** The chip did what it was told, and the bus broke after that. */
	EMUL_BD1688_TAKEN,
};

/**
 * @brief The light at a moment, in the counts a whole conversion at the maker's settings gives.
 *
 * @param us    The moment, in us of the uptime.
 * @param green What the chip's own light sends back, at the current 0x0f.
 * @param lamp  What the second lamp sends back.
 * @param dark  What is there without either.
 */
typedef void (*emul_bd1688_light_t)(int64_t us, uint32_t *green, uint32_t *lamp, uint32_t *dark);

/** What was done to the chip since emul_bd1688_reset_counts(). */
struct emul_bd1688_counts {
	/** Transfers, failed ones too, and the bytes of them on the wire, addresses too. */
	unsigned transfers, bytes;
	/** The first conversions after a beginning, and those that followed by themselves. */
	unsigned begun, free_running;
	/** The highest value BD1688_DRIVE was ever given. */
	uint8_t highest_drive;
};

/**
 * @brief Set the light the chip sees from now on.
 *
 * @param target The emulated chip.
 * @param light  Asked for it in the middle of each conversion; NULL for a wrist at rest.
 */
void emul_bd1688_light(const struct emul *target, emul_bd1688_light_t light);

/**
 * @brief Make transfers fail with -EIO.
 *
 * @param target The emulated chip.
 * @param first  The first to fail, 0 for the next one.
 * @param count  How many, UINT_MAX for all from there on; 0 for none.
 * @param fault  What the chip makes of them.
 * @param busy_ms How long each holds the processor before it fails, as the watch's bus driver does.
 */
void emul_bd1688_fail(const struct emul *target, unsigned first, unsigned count,
		      enum emul_bd1688_fault fault, unsigned busy_ms);

/**
 * @brief Make transfers take time, as on a wire at 400 kHz. They take none as it starts.
 *
 * Nobody else has the processor meanwhile, as nobody else has the bus.
 *
 * @param target The emulated chip.
 * @param us     How long each takes besides its bytes, 0 for none of it.
 */
void emul_bd1688_takes(const struct emul *target, unsigned us);

/**
 * @brief Set the chip's clock.
 *
 * @param target  The emulated chip.
 * @param permille How long its conversions take, of what the watch's do. 1000 as it starts.
 */
void emul_bd1688_speed(const struct emul *target, unsigned permille);

/**
 * @brief Set a register as the chip would have it.
 *
 * @param target The emulated chip.
 * @param reg    The register, 0x80 to 0x9f.
 * @param val    Its value.
 */
void emul_bd1688_set(const struct emul *target, uint8_t reg, uint8_t val);

/**
 * @brief A register as the chip has it.
 *
 * @param target The emulated chip.
 * @param reg    The register, 0x80 to 0x9f.
 *
 * @return Its value.
 */
uint8_t emul_bd1688_get(const struct emul *target, uint8_t reg);

/**
 * @brief Look at the chip's own light.
 *
 * @param target The emulated chip.
 *
 * @return Whether it is on.
 */
bool emul_bd1688_lit(const struct emul *target);

/**
 * @brief What was done to it since emul_bd1688_reset_counts().
 *
 * @param target The emulated chip.
 *
 * @return The counts.
 */
struct emul_bd1688_counts emul_bd1688_counts(const struct emul *target);

/**
 * @brief Count from nothing.
 *
 * @param target The emulated chip.
 */
void emul_bd1688_reset_counts(const struct emul *target);

#endif /* DRIVERS_EMUL_BD1688_H */
