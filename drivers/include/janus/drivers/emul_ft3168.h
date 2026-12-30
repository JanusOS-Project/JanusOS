/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief The emulated FT3168 (drivers/input/emul_ft3168.c), a focaltech,ft3168 on Zephyr's emulated
 * I2C bus: its supply, the fingers on it, and what is broken about it; and how often it was read
 * and reset
 */
#ifndef DRIVERS_EMUL_FT3168_H
#define DRIVERS_EMUL_FT3168_H

#include <zephyr/drivers/emul.h>

#include <stdbool.h>

/**
 * @brief The supply of a chip whose node has no vin-supply, off as the board starts. One that has
 * is supplied as that regulator's enable GPIO says, and this does nothing.
 *
 * @param target The emulated chip.
 * @param on     Whether it has power.
 */
void emul_ft3168_supply(const struct emul *target, bool on);

/** A contact the chip tells. */
struct emul_ft3168_contact {
	/** The number the chip gives it, 0 to 14, or -1 for none. */
	int id;
	/** Where it is. */
	int x, y;
};

/**
 * @brief The contacts the chip tells from now on, until they are set again.
 *
 * @param target The emulated chip.
 * @param a      The first.
 * @param b      The second: told as the first if that is none.
 */
void emul_ft3168_contacts(const struct emul *target, struct emul_ft3168_contact a,
			  struct emul_ft3168_contact b);

/** What is broken about the chip or its bus. */
enum emul_ft3168_fault {
	EMUL_FT3168_WELL,
	/** No answer to any transfer, as where there is no chip. */
	EMUL_FT3168_SILENT,
	/** 0xfe in every register, whatever resets it. */
	EMUL_FT3168_GARBAGE,
	/** SCL held low: every transfer fails, after as long as the watch's I2C driver waits. */
	EMUL_FT3168_STUCK,
};

/**
 * @brief Break the chip, or mend it, from the next transfer on.
 *
 * @param target The emulated chip.
 * @param fault  What is broken.
 */
void emul_ft3168_break(const struct emul *target, enum emul_ft3168_fault fault);

/** What was done to the chip since the board started. */
struct emul_ft3168_count {
	/** Transfers asked of it, those that failed too. */
	unsigned int transfers;
	/** Frames of contacts it told, awake. */
	unsigned int frames;
	/** Resets ended with its supply on, each of which it starts from. */
	unsigned int resets;
	/** Resets ended with its supply off, which did nothing. */
	unsigned int unsupplied;
};

/**
 * @brief How often the chip was read and reset.
 *
 * @param target The emulated chip.
 * @param count  Set to it.
 */
void emul_ft3168_count(const struct emul *target, struct emul_ft3168_count *count);

#endif /* DRIVERS_EMUL_FT3168_H */
