/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief Do Not Disturb: whether it is on, until when, and what turns it on and off.
 *
 * The rules are docs/architecture/quiet.md. The period of each day is "settings/quiet".
 */
#ifndef DATACENTER_TOPICS_QUIET_H
#define DATACENTER_TOPICS_QUIET_H

#include "datacenter/datacenter.h"

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** What a control that shows Do Not Disturb has to tell. */
enum dc_quiet_look {
	DC_QUIET_OFF, /**< It is off and does not turn on by itself. */
	/** It is off, and "settings/quiet" turns it on later: struct dc_quiet_now::change. */
	DC_QUIET_LATER,
	DC_QUIET_ON, /**< It is on. */
};

/** Which day a moment is on, seen from today, by the watch's zone. */
enum dc_quiet_day {
	DC_QUIET_NEVER, /**< There is no such moment. */
	DC_QUIET_TODAY, /**< Today. */
	DC_QUIET_TOMORROW, /**< Tomorrow. */
	DC_QUIET_AFTER, /**< Later than that. */
};

/** A moment to be shown. */
struct dc_quiet_moment {
	/** Seconds since the epoch, 0 with #DC_QUIET_NEVER or while the clock is not set. */
	uint32_t epoch;
	/** The local minute of its day, 0 to 1439. */
	uint16_t minute;
	/** An enum dc_quiet_day. */
	uint8_t day;
};

/** Do Not Disturb as it is now. */
struct dc_quiet_now {
	/** 1 while nothing may disturb. */
	uint8_t on;
	/** An enum dc_quiet_look. */
	uint8_t look;
	/** An enum dc_quiet_day of the moment below. */
	uint8_t day;
	/**
	 * The local minute of the day at which that ends that is so now: at which it turns off
	 * while it is on, and at which it turns on with #DC_QUIET_LATER.
	 */
	uint16_t minute;
};

/** How to turn it on or off. */
enum dc_quiet_choice {
	/** Off: a time that was chosen ends, and so does the night that now is in. */
	DC_QUIET_SET_OFF,
	DC_QUIET_SET_HOUR, /**< For an hour. */
	/** Until 9:00, today's between 0:00 and 8:00 and tomorrow's else. */
	DC_QUIET_SET_MORNING,
	DC_QUIET_SET_ON, /**< Until it is turned off. */
	/** Until the period of "settings/quiet" ends, this one or the next. */
	DC_QUIET_SET_PERIOD,
};

/** Most choices there are at a time. */
#define DC_QUIET_CHOICES 3

/** Result of "quiet/choices": the ways to turn it on now, in the order to show them. */
struct dc_quiet_choices {
	/** How many there are. */
	uint8_t count;
	/** The ways. */
	struct {
		/** An enum dc_quiet_choice. */
		uint8_t choice;
		/** 1 if it can be chosen now. 0 for "until 9:00" while nobody has set the clock. */
		uint8_t can;
		/**
		 * When Do Not Disturb would then really end, with a period that takes over
		 * included. #DC_QUIET_NEVER for never.
		 */
		struct dc_quiet_moment end;
	} list[DC_QUIET_CHOICES];
};

/** Arguments of "quiet/set". */
struct dc_quiet_set {
	/** An enum dc_quiet_choice. */
	uint8_t choice;
};

/**
 * State "quiet/now". Published when it changes, at the start of a minute at the latest. Whoever is
 * about to disturb the user reads it at that moment.
 */
extern const struct dc_topic dc_quiet_now;
/**
 * Query "quiet/choices": what the user can choose from now. No key. Result: struct
 * dc_quiet_choices. #DC_ENODATA while the settings are still being read at boot.
 */
extern const struct dc_topic dc_quiet_choices;
/**
 * Command "quiet/set": turn it on or off as the user has chosen. Arguments: struct dc_quiet_set; no
 * result. The new "quiet/now" is published before the reply. #DC_EINVAL for a choice that there is
 * not now; #DC_ENODATA as with "quiet/choices".
 */
extern const struct dc_topic dc_quiet_set;

#ifdef __cplusplus
}
#endif

#endif /* DATACENTER_TOPICS_QUIET_H */
