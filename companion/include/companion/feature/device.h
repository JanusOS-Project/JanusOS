/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief What the watch is, its battery, and finding it. On the companion's thread only.
 */
#ifndef COMPANION_FEATURE_DEVICE_H
#define COMPANION_FEATURE_DEVICE_H

#include <stdbool.h>
#include <stdint.h>

/** @brief What the watch is. Texts are UTF-8 and NUL-terminated. */
struct feature_identity {
	/** The board's model. */
	char model[32];
	/** JanusOS's version. */
	char firmware[32];
	/** The serial number, empty if there is none. */
	char serial[24];
	/** The name its user gave it. */
	char name[32];
	/** The version of the JBM beside it, empty if it is not known, or not yet. */
	char boot_manager[32];
};

/**
 * @brief Get what the watch is.
 *
 * @param out Set to it.
 * @return 0, or -EAGAIN while it is starting.
 */
int feature_identity(struct feature_identity *out);

/** @brief What the battery is doing. */
enum feature_charge {
	FEATURE_CHARGE_UNKNOWN, /**< The charger cannot tell. */
	FEATURE_CHARGE_NONE, /**< Not charging, on a charger or not. */
	FEATURE_CHARGE_CHARGING, /**< Charging. */
	FEATURE_CHARGE_FULL, /**< Full, on the charger. */
};

/** @brief The battery. */
struct feature_battery {
	/** Charge, 0 to 100. */
	uint8_t percent;
	/** An enum feature_charge. */
	uint8_t charge;
	/** Whether external_power means anything. */
	bool has_external_power;
	/** Power is at the charger's input. */
	bool external_power;
};

/**
 * @brief Get the battery as of now.
 *
 * @param out Set to it.
 * @return 0, or -EAGAIN before the first reading.
 */
int feature_battery(struct feature_battery *out);

/** Longest time the watch draws attention, in seconds */
#define FEATURE_LOCATE_MAX_S 30

/**
 * @brief Have the watch draw attention, by who shows "phone/locate".
 *
 * It ends by itself, also when the phone is gone meanwhile, or when the user of the watch stops it.
 *
 * @param seconds How long from now, at most #FEATURE_LOCATE_MAX_S. 0 stops it.
 * @return 0, or -EINVAL.
 */
int feature_locate(unsigned int seconds);

/**
 * @brief Get for how much longer the watch draws attention.
 *
 * @return Seconds, rounded up. 0 if it does not.
 */
unsigned int feature_locating(void);

#endif /* COMPANION_FEATURE_DEVICE_H */
