/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief The emulated ETA4662 (drivers/charger/emul_eta4662.c), an eta,eta4662 on Zephyr's emulated
 * I2C bus: its registers set and read as the chip has them, and the chip's own doing, an input that
 * comes and goes and a charge that ends, as nINT then tells its driver
 */
#ifndef DRIVERS_EMUL_ETA4662_H
#define DRIVERS_EMUL_ETA4662_H

#include <zephyr/drivers/emul.h>

#include <stdbool.h>
#include <stdint.h>

/**
 * @brief Set a register as the chip would have it, read-only ones too.
 *
 * @param target The emulated chip.
 * @param reg    The register.
 * @param val    Its value.
 */
void emul_eta4662_set(const struct emul *target, uint8_t reg, uint8_t val);

/**
 * @brief A register as the chip has it.
 *
 * @param target The emulated chip.
 * @param reg    The register.
 *
 * @return Its value.
 */
uint8_t emul_eta4662_get(const struct emul *target, uint8_t reg);

/**
 * @brief The reads of more than one byte asked of it so far.
 *
 * @param target The emulated chip.
 *
 * @return How many.
 */
int emul_eta4662_long_reads(const struct emul *target);

/**
 * @brief The register writes sent to it so far, since the board started: also those that change
 * nothing, that go to read-only bits, or that a silent chip did not take. What emul_eta4662_set()
 * and emul_eta4662_input() do is none.
 *
 * @param target The emulated chip.
 *
 * @return How many.
 */
int emul_eta4662_writes(const struct emul *target);

/** R08's CHG_STAT, the charge's state on an input. */
enum emul_eta4662_charge {
	/* Not charging: a fault, or CEB, stopped it */
	EMUL_ETA4662_STOPPED,
	EMUL_ETA4662_PRECHARGE,
	EMUL_ETA4662_CHARGING,
	EMUL_ETA4662_DONE,
};

/**
 * @brief The input there or not, and the charge's state on it, as R08's PG_STAT and CHG_STAT then
 * report (CHG_STAT 0 without one); nINT pulsed, if the chip has one, when they change.
 *
 * @param target The emulated chip.
 * @param input  Whether an input is there.
 * @param charge The charge's state on it.
 */
void emul_eta4662_input(const struct emul *target, bool input, enum emul_eta4662_charge charge);

/**
 * @brief The charge's state, as R08's CHG_STAT reports.
 *
 * @param target The emulated chip.
 *
 * @return The state, EMUL_ETA4662_STOPPED without an input.
 */
enum emul_eta4662_charge emul_eta4662_charge(const struct emul *target);

/**
 * @brief Whether an input is there, as R08 reports.
 *
 * @param target The emulated chip.
 *
 * @return true if one is.
 */
bool emul_eta4662_has_input(const struct emul *target);

/**
 * @brief A chip that does not answer from now on, its every transfer failed; or one that does
 * again.
 *
 * @param target The emulated chip.
 * @param silent true for one that does not answer.
 */
void emul_eta4662_silent(const struct emul *target, bool silent);

/**
 * @brief A chip that holds the bus from now on, as one with SCL held low does: the next transfer
 * asked of it never returns.
 *
 * @param target The emulated chip.
 */
void emul_eta4662_stuck(const struct emul *target);

#endif /* DRIVERS_EMUL_ETA4662_H */
