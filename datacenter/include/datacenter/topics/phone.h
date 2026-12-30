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

/** What is known of what a phone plays. */
enum dc_music_state {
	DC_MUSIC_NO_PHONE, /**< No phone is connected, or it cannot tell. */
	/** The app on the phone may not see what plays: its user has to allow it there. */
	DC_MUSIC_NOT_ALLOWED,
	DC_MUSIC_NOTHING, /**< Nothing plays and nothing is ready to. */
	DC_MUSIC_TRACK, /**< There is a track, playing or paused. */
};

/** Music control actions. */
enum dc_music_action {
	DC_MUSIC_PLAY, /**< Play. */
	DC_MUSIC_PAUSE, /**< Pause. */
	DC_MUSIC_NEXT, /**< Next track. */
	DC_MUSIC_PREV, /**< Previous track. */
	DC_MUSIC_VOLUME, /**< Set the volume to struct dc_phone_music_ctl::value. */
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
	/** Tell what it plays and be asked for it, for "phone/music" and its commands. */
	uint8_t media;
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

/** What the phone is playing. Everything but state is 0 or empty without a track. */
struct dc_phone_music {
	/** An enum dc_music_state. */
	uint8_t state;
	/** 1 while playing. */
	uint8_t playing;
	/** 1 if there is a next track to go to. */
	uint8_t can_next;
	/** 1 if there is a track to go back to. */
	uint8_t can_prev;
	/** 1 if the volume is known and can be set. */
	uint8_t can_volume;
	/** Volume, 0 to 100. */
	uint8_t volume;
	/** How fast the position goes on while playing, in percent of real time. */
	uint16_t rate_percent;
	/** Position in the track at at_ms, in ms. */
	uint32_t position_ms;
	/** osal_time_ms() for which position_ms was given, modulo 2^32. */
	uint32_t at_ms;
	/** Length of the track in ms, 0 if it is not known or has no end. */
	uint32_t duration_ms;
	/** The cover of this track, as "phone/cover" names it. 0 for none. */
	uint32_t cover;
	/** Track title. */
	char title[96];
	/** Artist. */
	char artist[64];
	/** The app on the phone that plays it. */
	char player[32];
	/** The line of the lyrics that is sung now. Empty if there are none. */
	char line[128];
};

/** Arguments of "phone/music_ctl". */
struct dc_phone_music_ctl {
	/** An enum dc_music_action. */
	uint8_t action;
	/** With #DC_MUSIC_VOLUME the new volume, 0 to 100. */
	uint8_t value;
};

/** Arguments of "phone/music_follow". */
struct dc_phone_music_follow {
	/**
	 * 1 while somebody looks at what plays: the phone then sends each line, each change of the
	 * volume and the cover. 0 for what plays and whether it does alone.
	 */
	uint8_t on;
};

/** Most bytes of a cover. */
#define DC_COVER_MAX 32768
/** Longest edge of a cover in pixels. */
#define DC_COVER_EDGE 200

/** The cover that the watch has, a baseline JPEG. */
struct dc_phone_cover {
	/** Which one: dc_phone_music::cover of its track. 0 for none. */
	uint32_t id;
	/** Its bytes, at most #DC_COVER_MAX. */
	uint32_t size;
};

/** Key of "phone/cover_read". */
struct dc_phone_cover_at {
	/** The cover, dc_phone_cover::id. */
	uint32_t id;
	/** The first byte wanted. */
	uint32_t offset;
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
/**
 * Command "phone/music_ctl": have the phone do something with what plays. Arguments: struct
 * dc_phone_music_ctl; no result. #DC_OK once the phone has done it, "phone/music" follows. A volume
 * may be passed over for a later one: it gets #DC_OK as well, as soon as the later one comes.
 * #DC_EINVAL for an unknown action or a volume above 100, #DC_ENODATA without a phone that can,
 * #DC_EBUSY if too much waits or the phone refuses, #DC_ETIMEOUT without an answer.
 */
extern const struct dc_topic dc_phone_music_ctl;
/**
 * Command "phone/music_follow". Arguments: struct dc_phone_music_follow; no result. It is kept for
 * a phone that comes later.
 */
extern const struct dc_topic dc_phone_music_follow;
/** State "phone/cover": published once all of a cover has come. */
extern const struct dc_topic dc_phone_cover;
/**
 * Query "phone/cover_read": the bytes of the cover from an offset on, as many as fit. Key:
 * struct dc_phone_cover_at. #DC_ENODATA if the watch has another one by now, #DC_EINVAL for an
 * offset past the end.
 */
extern const struct dc_topic dc_phone_cover_read;

#ifdef __cplusplus
}
#endif

#endif /* DATACENTER_TOPICS_PHONE_H */
