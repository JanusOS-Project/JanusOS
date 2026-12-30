/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief Phone topics. The link owns pairing, the companion the rest
 * (docs/architecture/companion.md).
 *
 * Text that came from a phone, such as its name, is data: show it as it is, never as a template.
 */
#ifndef DATACENTER_TOPICS_PHONE_H
#define DATACENTER_TOPICS_PHONE_H

#include "datacenter/datacenter.h"

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Phone platform. */
enum dc_phone_platform {
	DC_PHONE_UNKNOWN, /**< Not known yet. */
	DC_PHONE_ANDROID, /**< Android. */
	DC_PHONE_IOS, /**< iOS. */
	DC_PHONE_DESKTOP, /**< A computer, as in tests. */
};

/** What there is between the watch and a phone. */
enum dc_phone_state {
	/**
	 * No link to a phone in this build, or it failed to start, or it has not read yet which
	 * phones it knows, just after boot.
	 */
	DC_PHONE_UNAVAILABLE,
	DC_PHONE_NONE, /**< No phone is known. One can be paired. */
	DC_PHONE_AWAY, /**< A phone is known and has no session. */
	DC_PHONE_CONNECTED, /**< A companion has a session. */
};

/** Whether the phone can do something, a field of "phone/features". */
enum dc_phone_feature {
	DC_FEATURE_UNKNOWN, /**< #DC_PHONE_UNAVAILABLE. */
	DC_FEATURE_UNPAIRED, /**< #DC_PHONE_NONE. */
	DC_FEATURE_AWAY, /**< #DC_PHONE_AWAY. */
	DC_FEATURE_MISSING, /**< Connected, and its app does not have it. A newer one may. */
	DC_FEATURE_READY, /**< Connected, and it does it now. */
	DC_FEATURE_NEVER, /**< Connected, and no app for this phone will ever have it. */
};

/** Where the question is whether somebody may connect, a phone's pairing or a client's. */
enum dc_pairing_state {
	DC_PAIRING_IDLE, /**< None. */
	DC_PAIRING_ASKING, /**< The user has to compare the number and answer. */
	DC_PAIRING_WAITING, /**< Answered with yes, and the other side has not finished. */
	DC_PAIRING_DONE, /**< The phone is known now, or the client may use the watch. */
	DC_PAIRING_FAILED, /**< Refused on either side, not answered in time, or lost. */
};

/** Music control actions. */
enum dc_music_action {
	DC_MUSIC_PLAY, /**< Play. */
	DC_MUSIC_PAUSE, /**< Pause. */
	DC_MUSIC_NEXT, /**< Next track. */
	DC_MUSIC_PREV, /**< Previous track. */
	DC_MUSIC_VOL_UP, /**< Louder. */
	DC_MUSIC_VOL_DOWN, /**< Quieter. */
};

/** Connection to the phone. */
struct dc_phone_link {
	/** An enum dc_phone_state. */
	uint8_t state;
	/** An enum dc_phone_platform, of the last session. */
	uint8_t platform;
	/** The phone's name, of the last session. Empty before the first. */
	char name[32];
};

/**
 * What the phone can do, by what its app lists and never by its version
 * (docs/architecture/phone-features.md). Each #DC_U8 field is a feature, an enum dc_phone_feature,
 * and its name is what struct apps_desc needs.
 */
struct dc_phone_features {
	/** Ring, for "phone/find". */
	uint8_t ring;
	/** 1 while a feature is #DC_FEATURE_MISSING: a newer app may do more for the watch. */
	uint8_t update;
};

/**
 * Somebody who wants to connect: a phone that pairs, or a web page or an app that asks through the
 * serial service (docs/architecture/link-session.md). The watch asks about one at a time.
 */
struct dc_phone_pairing {
	/** An enum dc_pairing_state. */
	uint8_t state;
	/** The number to compare while asking, 0 to 999999, shown with six digits. */
	uint32_t number;
	/** While asking, osal_time_ms() when no answer counts as a no, modulo 2^32; else 0. */
	uint32_t until_ms;
};

/** Arguments of "phone/pair_reply". */
struct dc_phone_pair_reply {
	/** 1 if the numbers are the same, 0 to refuse. */
	uint8_t accept;
};

/** Arguments of "phone/find". */
struct dc_phone_find {
	/** How long the phone rings, in seconds, 1 to 60. 0 stops it. */
	uint8_t seconds;
};

/** The phone looks for the watch. */
struct dc_phone_locate {
	/** 1 while the watch has to draw attention. */
	uint8_t on;
	/** osal_time_ms() when it ends by itself, modulo 2^32. */
	uint32_t until_ms;
};

/** What the phone is playing. */
struct dc_phone_music {
	/** 1 while playing. */
	uint8_t playing;
	/** Volume, 0 to 100. */
	uint8_t volume;
	/** Position in the track, seconds. */
	uint16_t position_s;
	/** Length of the track, seconds. */
	uint16_t duration_s;
	/** Track title. */
	char title[48];
	/** Artist. */
	char artist[32];
};

/** Arguments of "phone/music_ctl". */
struct dc_phone_music_ctl {
	/** An enum dc_music_action. */
	uint8_t action;
};

/** State "phone/link". */
extern const struct dc_topic dc_phone_link;
/** State "phone/features", by the companion. */
extern const struct dc_topic dc_phone_features;
/** State "phone/music". */
extern const struct dc_topic dc_phone_music;
/** State "phone/pairing", by the link. DONE and FAILED go back to IDLE by themselves after 3 s. */
extern const struct dc_topic dc_phone_pairing;
/**
 * Command "phone/pair_reply": the user's answer. Arguments: struct dc_phone_pair_reply; no result.
 * #DC_ENODATA if nothing is asked.
 */
extern const struct dc_topic dc_phone_pair_reply;
/**
 * Command "phone/forget": forget every phone and disconnect. No arguments, no result. #DC_OK once
 * the bonds are gone.
 */
extern const struct dc_topic dc_phone_forget;
/** State "phone/locate", by the companion. */
extern const struct dc_topic dc_phone_locate;
/** Command "phone/locate_stop": the user has found the watch. No arguments, no result. */
extern const struct dc_topic dc_phone_locate_stop;
/**
 * Command "phone/find": make the phone ring. Arguments: struct dc_phone_find; no result.
 * #DC_ENODATA without a phone that can ring; #DC_EBUSY if it refuses; #DC_ETIMEOUT if it does not
 * answer in 10 s; #DC_EINVAL for more than 60 s.
 */
extern const struct dc_topic dc_phone_find;
/** Command "phone/music_ctl". Arguments: struct dc_phone_music_ctl. */
extern const struct dc_topic dc_phone_music_ctl;

#ifdef __cplusplus
}
#endif

#endif /* DATACENTER_TOPICS_PHONE_H */
