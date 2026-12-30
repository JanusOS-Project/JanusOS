/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief Power topics, owned by the power service.
 */
#ifndef DATACENTER_TOPICS_POWER_H
#define DATACENTER_TOPICS_POWER_H

#include "datacenter/datacenter.h"

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Battery charging status. An attached supply can still leave charging stopped. */
enum dc_charge {
	DC_CHARGE_NONE, /**< Discharging or charging stopped. */
	DC_CHARGE_CHARGING, /**< On the charger, charging. */
	DC_CHARGE_FULL, /**< On the charger, full. */
	DC_CHARGE_UNKNOWN, /**< Neither charger status nor battery current is available. */
};

/** External power is independent of whether the cell is charging. */
enum dc_supply {
	DC_SUPPLY_UNKNOWN, /**< No valid input status. */
	DC_SUPPLY_BATTERY, /**< The input is offline. */
	DC_SUPPLY_EXTERNAL, /**< A supply is present, even if charging has stopped. */
};

/** Current warning, including the recovery band. */
enum dc_battery_level {
	DC_BATTERY_OK, /**< Above the warning levels. */
	DC_BATTERY_LOW, /**< Offer power saving. */
	DC_BATTERY_CRITICAL, /**< Ask the user to charge the watch. */
};

/** Battery. */
struct dc_power_battery {
	/** Charge, 0 to 100. */
	uint8_t percent;
	/** An enum dc_charge. Test explicitly for CHARGING or FULL. */
	uint8_t charging;
	/** Battery voltage. */
	uint16_t millivolts;
	/** An enum dc_supply. */
	uint8_t supply;
	/** An enum dc_battery_level, retained for late subscribers. */
	uint8_t level;
};

/** Effective display and motion policy. User preferences remain in settings/display. */
struct dc_power_profile {
	/** Seconds of inactivity, zero for the port default. */
	uint16_t timeout_s;
	/** Interactive brightness in percent. */
	uint8_t brightness;
	/** Allow wrist gestures. */
	uint8_t wrist;
	/** Use slow advertising even on an interactive screen. */
	uint8_t slow_advertising;
};

/** State "power/profile". */
extern const struct dc_topic dc_power_profile;

/** What a power/alert is about. */
enum dc_power_alert_kind {
	DC_POWER_LOW, /**< The charge fell below CONFIG_JANUS_POWER_LOW_PCT. */
	DC_POWER_CRITICAL, /**< The charge fell below CONFIG_JANUS_POWER_CRITICAL_PCT. */
	DC_POWER_PLUGGED, /**< Put on the charger. */
	DC_POWER_UNPLUGGED, /**< Taken off the charger. */
	DC_POWER_FULL, /**< On the charger, now full. */
	DC_POWER_SAVER_OFF, /**< Power saving turned itself off on the charger. */
};

/** Something about the battery the user may want told. */
struct dc_power_alert {
	/** An enum dc_power_alert_kind. */
	uint8_t kind;
	/** The charge when it happened, 0 to 100. */
	uint8_t percent;
};

/** Fields of struct dc_power_saver, by number: bit i of a saver_set mask is field i. */
enum {
	DC_SAVER_ON, /**< on */
	DC_SAVER_AVAILABLE, /**< available */
	DC_SAVER_REASON, /**< reason */
};

/** Why power saving cannot be turned on. */
enum dc_saver_reason {
	DC_SAVER_OK, /**< It can. */
	DC_SAVER_CHARGING, /**< The watch is on the charger. */
};

/** Power saver, the user's switch; the power service turns it off on the charger. */
struct dc_power_saver {
	/** 1 when power saving is on. The only field stored. */
	uint8_t on;
	/** 1 when it can be turned on now; 0 on the charger. */
	uint8_t available;
	/** An enum dc_saver_reason: why it cannot, when available is 0. */
	uint8_t reason;
};

/** Arguments of "power/saver_set": only the fields marked in mask change. */
struct dc_power_saver_set {
	/**
	 * Bit i set: field i (DC_SAVER_*) of @c v is the new value; only DC_SAVER_ON may be
	 * set.
	 */
	uint32_t mask;
	/** The new values of the marked fields. */
	struct dc_power_saver v;
};

/**
 * State "power/battery": published when the percentage or the charging state changes, at once
 * on plugging in or out; millivolts only comes along.
 */
extern const struct dc_topic dc_power_battery;
/** State "power/saver". */
extern const struct dc_topic dc_power_saver;
/**
 * Event "power/alert": the charge falling below a threshold, once until it has come back above
 * the threshold by CONFIG_JANUS_POWER_ALERT_HYST_PCT; plugging in, unplugging, getting full;
 * power saving turning itself off. Each subscriber holds 4.
 */
extern const struct dc_topic dc_power_alert;
/**
 * Command "power/saver_set": turn power saving on or off. Arguments: struct
 * dc_power_saver_set; no result. #DC_EINVAL, changing nothing, for a mask of 0 or with any bit
 * but DC_SAVER_ON; #DC_EBUSY, changing nothing, for turning it on while on the charger. Turning
 * it off always works.
 */
extern const struct dc_topic dc_power_saver_set;

#ifdef __cplusplus
}
#endif

#endif /* DATACENTER_TOPICS_POWER_H */
