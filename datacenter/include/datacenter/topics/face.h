/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief Watch face topics, published by the gui's watch face engine.
 */
#ifndef DATACENTER_TOPICS_FACE_H
#define DATACENTER_TOPICS_FACE_H

#include "datacenter/datacenter.h"

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** The clock as a face shows it, beyond what time/clock has. */
struct dc_face_clock {
	/**
	 * The second of the minute, 0 to 59, worked out from time/clock's minute_uptime_ms. Once
	 * the minute is over it stays 59 until the next time/clock is out, so that it never goes
	 * to 0 under the minute before.
	 */
	uint8_t second;
};

/**
 * State "face/clock": published by the watch face engine at the start of every second, while a face
 * is built, on the screen or not; not at all while there is none. The time service publishes no
 * second: faces that show one bind face/clock.second.
 */
extern const struct dc_topic dc_face_clock;

/** Fields of struct dc_face_watchface, by number: bit i of a watchface_set mask is field i. */
enum {
	DC_FACE_WATCHFACE_NAME, /**< name */
	DC_FACE_WATCHFACE_OPT0, /**< opt0 */
	DC_FACE_WATCHFACE_OPT1, /**< opt1 */
	DC_FACE_WATCHFACE_OPT2, /**< opt2 */
	DC_FACE_WATCHFACE_OPT3, /**< opt3 */
	DC_FACE_WATCHFACE_SLOT0, /**< slot0 */
	DC_FACE_WATCHFACE_SLOT1, /**< slot1 */
	DC_FACE_WATCHFACE_SLOT2, /**< slot2 */
	DC_FACE_WATCHFACE_SLOT3, /**< slot3 */
};

/**
 * The face in use and how it is set up. Which values an option or a slot takes is the face's
 * own, in its face.txt: the engine takes one the face does not have as the default.
 */
struct dc_face_watchface {
	/** The face, the name of its package, such as "modular". */
	char name[24];
	/** The face's options, in the order its face.txt lists them; 0 is the first value. */
	uint8_t opt0, opt1, opt2, opt3;
	/**
	 * What each complication slot shows: 0 is the default face.txt gives it, k the k-th thing
	 * its face.txt lists for the slot.
	 */
	uint8_t slot0, slot1, slot2, slot3;
};

/** Arguments of "face/watchface_set": only the fields marked in mask change. */
struct dc_face_watchface_set {
	/** Bit i set: field i (DC_FACE_WATCHFACE_*) of @c v is the new value. */
	uint32_t mask;
	/** The new values of the marked fields. */
	struct dc_face_watchface v;
};

/**
 * State "face/watchface": published by the watch face engine once the first face is in use, and
 * again each time the face in use, or one of its options or slots, changes. The engine keeps
 * them itself, each face's options and slots its own.
 */
extern const struct dc_topic dc_face_watchface;

/**
 * Command "face/watchface_set": put another face on, at once and with no transition, or change
 * the options or slots of a face, the one named or else the face in use. Handled by the engine
 * on the gui thread, which keeps what changed and publishes face/watchface before the reply.
 * Arguments: struct dc_face_watchface_set; no result. #DC_EINVAL, changing nothing, for a mask
 * of 0 or a bit past the fields, an empty name, a face that is not there or does not load or
 * build, or before the first face is in use. #DC_EBUSY, changing nothing, when another set is
 * already in progress, no component slot is free, or temporary resources are exhausted. Any
 * option or slot value is taken.
 */
extern const struct dc_topic dc_face_watchface_set;

#ifdef __cplusplus
}
#endif

#endif /* DATACENTER_TOPICS_FACE_H */
