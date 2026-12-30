/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief What a companion protocol is to the host, and the host to it
 * (docs/architecture/companion.md, "Protocols").
 *
 * Everything here runs on the companion's thread, so a protocol needs no lock. Nothing in it may
 * wait but companion_session_send() and companion_session_key(), and nothing may allocate: the
 * memory of a session is there from the start.
 */
#ifndef COMPANION_PROTOCOL_H
#define COMPANION_PROTOCOL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** @brief The connection of one phone, while it is there. The host's. */
struct companion_session;

/** @brief What a phone may want to hear of, a set of bits. The features have the values. */
enum companion_change {
	COMPANION_BATTERY = 1 << 0, /**< feature_battery() */
	COMPANION_TODAY = 1 << 1, /**< feature_today() */
	COMPANION_SETTINGS = 1 << 2, /**< feature_settings() */
	COMPANION_LOCATE = 1 << 3, /**< feature_locating() */
	COMPANION_BOOT_MANAGER = 1 << 4, /**< boot_manager of feature_identity() */
};

/** @brief Why the watch ends a session by itself. */
enum companion_end {
	COMPANION_RESTART, /**< It restarts or turns off, and will be back. */
	COMPANION_FORGOTTEN, /**< Its user has it forget the phone. */
};

/**
 * @brief What a phone can do for the watch, or cannot (docs/architecture/phone-features.md). A
 * set of them has the bit 1 << feature for each.
 */
enum companion_feature {
	COMPANION_FEATURE_RING, /**< Ring. */
	COMPANION_FEATURE_MEDIA, /**< Whatever has to do with what it plays. */
	COMPANION_FEATURES, /**< How many there are. */
};

/** @brief What the watch may ask a phone for. Each belongs to a feature, host_feature(). */
enum companion_ask {
	COMPANION_RING, /**< Ring. */
	COMPANION_MEDIA, /**< Do something with what it plays. */
	COMPANION_FOLLOW, /**< Send all that changes of what it plays, or no longer. */
	COMPANION_COVER, /**< Give a piece of a cover. */
	COMPANION_ASKS, /**< How many there are. */
};

/** @brief What a phone can do with what it plays. */
enum companion_media_action {
	COMPANION_MEDIA_PLAY, /**< Play. */
	COMPANION_MEDIA_PAUSE, /**< Pause. */
	COMPANION_MEDIA_NEXT, /**< Go to the next track. */
	COMPANION_MEDIA_PREVIOUS, /**< Go back to the one before. */
	COMPANION_MEDIA_VOLUME, /**< Set the volume. */
};

/** @brief A request to the phone. */
struct companion_request {
	/** Which one, and with it the member that counts. */
	enum companion_ask ask;
	union {
		/** #COMPANION_RING */
		struct {
			/** How long, 0 to stop. */
			uint8_t seconds;
		} ring;
		/** #COMPANION_MEDIA */
		struct {
			enum companion_media_action action;
			/** The new volume, 0 to 100. */
			uint8_t volume;
		} media;
		/** #COMPANION_FOLLOW */
		struct {
			bool on;
			/** The longest edge of a cover in pixels, and its most bytes. */
			uint16_t cover_edge;
			uint32_t cover_bytes;
		} follow;
		/** #COMPANION_COVER */
		struct {
			uint32_t cover, offset;
			/**
			 * Room for so many bytes from the offset on, which stays until the answer.
			 * The protocol may ask for fewer.
			 */
			uint8_t *into;
			uint32_t size;
		} cover;
	};
};

/** @brief What became of a request. */
struct companion_answer {
	/**
	 * 0; -ETIMEDOUT if the phone did not answer; -ENOTCONN if its session has ended; -EBADMSG
	 * if its answer makes no sense; another negative errno if it refuses.
	 */
	int rc;
	/** #COMPANION_COVER: the size of the whole cover, and how much is at into now. */
	uint32_t total, len;
};

/** Requests that wait for their answer at a time in a session. The host asks for no more. */
#define COMPANION_REQUESTS_MAX 12

/** @brief A protocol: its functions, and what it needs of the host. */
struct companion_protocol {
	/** For the log. */
	const char *name;
	/** Memory of a session, companion_session_data(). Zeroed before each opened(). */
	size_t session_size;
	/**
	 * Packets of the longest size the host has to keep while the protocol is at another. One
	 * more, and the link ends the connection. Some short ones fit besides.
	 */
	unsigned int queue_packets;
	/** A phone is there. An error ends the session, without closed(). */
	int (*opened)(struct companion_session *s);
	/** One packet, in order, valid during the call. An error ends the session. */
	int (*input)(struct companion_session *s, const uint8_t *packet, size_t len);
	/**
	 * Some of what companion_session_watch() asked for has changed, or is there for the first
	 * time.
	 */
	void (*changed)(struct companion_session *s, unsigned int what);
	/** The time set with companion_session_wake() is over. */
	void (*wake)(struct companion_session *s);
	/**
	 * Ask the phone, which has the feature. The answer is given later, and once, with
	 * companion_session_answered(). It is never given from here. NULL if the protocol cannot
	 * ask, and then its phones have no feature.
	 *
	 * @return 0 if it is on its way, or a negative errno: no answer follows.
	 */
	int (*ask)(struct companion_session *s, const struct companion_request *request,
		   uint32_t token);
	/** The watch ends the session: the time for a last word. NULL if the protocol has none. */
	void (*ending)(struct companion_session *s, enum companion_end why);
	/**
	 * It is over, whoever ended it. Operations of features that were under way answer no more.
	 */
	void (*closed)(struct companion_session *s);
};

/** @brief The Janus Companion Protocol (docs/architecture/companion-protocol.md). */
extern const struct companion_protocol companion_janus;

/**
 * @brief Get the protocol's memory.
 *
 * @param s The session.
 * @return The session_size bytes it asked for.
 */
void *companion_session_data(struct companion_session *s);

/**
 * @brief Get the longest packet that may be sent now. It may grow during a session.
 *
 * @param s The session.
 * @return Its size in bytes.
 */
size_t companion_session_packet(struct companion_session *s);

/**
 * @brief Send a packet. May wait for the radio.
 *
 * @param s      The session.
 * @param packet The packet, which is copied.
 * @param len    Its length, companion_session_packet() at most.
 * @return 0, or a negative errno: the session has ended then, as by companion_session_close().
 */
int companion_session_send(struct companion_session *s, const void *packet, size_t len);

/**
 * @brief End the session once everything sent is out. closed() follows, and nothing before it.
 *
 * @param s The session.
 */
void companion_session_close(struct companion_session *s);

/**
 * @brief End the session as companion_session_close() does, and have the watch forget this phone:
 * it has to be paired with again. The phone may be gone already.
 *
 * @param s The session.
 */
void companion_session_forget(struct companion_session *s);

/** Bytes of a key, companion_session_key() */
#define COMPANION_KEY 32
/** Bytes of a Bluetooth address, companion_session_key() */
#define COMPANION_ADDRESS 6

/**
 * @brief Let the phone use the link's serial service, and with it write firmware, without a
 * question to the watch's user: they were asked as it was paired with. May wait for what the link
 * is at.
 *
 * @param s    The session.
 * @param key  Set to a new key, #COMPANION_KEY bytes. The one before is no longer good.
 * @param boot Set to the Bluetooth address of the watch's boot manager, #COMPANION_ADDRESS bytes in
 *             the order it is written in, or all 0 if the link does not know it.
 * @return For how many seconds the key is good while no connection uses it, or a negative errno.
 */
int companion_session_key(struct companion_session *s, uint8_t key[COMPANION_KEY],
			  uint8_t boot[COMPANION_ADDRESS]);

/** companion_session_wake(): not at all */
#define COMPANION_NEVER UINT32_MAX

/**
 * @brief Call wake() after a while, once. Replaces the time set before.
 *
 * @param s        The session.
 * @param after_ms Milliseconds from now, or #COMPANION_NEVER.
 */
void companion_session_wake(struct companion_session *s, uint32_t after_ms);

/**
 * @brief Hear of these changes from now on, and of no others. What is asked for anew comes at
 * once if it has a value. What nobody asks for costs nothing.
 *
 * @param s    The session.
 * @param what A set of enum companion_change.
 * @retval 0       changed() is called for them.
 * @retval -ENOMEM Out of memory: for some it is not.
 */
int companion_session_watch(struct companion_session *s, unsigned int what);

/** @brief A phone's operating system. */
enum companion_platform {
	COMPANION_PLATFORM_UNKNOWN, /**< It did not say. */
	COMPANION_PLATFORM_ANDROID, /**< Android. */
	COMPANION_PLATFORM_IOS, /**< iOS. */
	COMPANION_PLATFORM_DESKTOP, /**< A computer, as in tests. */
};

/** @brief Who is there. */
struct companion_phone {
	/** Its operating system. */
	enum companion_platform platform;
	/**
	 * Its name, for the user of the watch, NUL-terminated. Cleaned of control characters here.
	 */
	const char *name;
	/** What it can do now: a set of enum companion_feature. */
	unsigned int features;
};

/**
 * @brief The phone has introduced itself: the watch shows it as connected from now on, until the
 * session ends.
 *
 * @param s     The session.
 * @param phone What it said, which is copied.
 */
void companion_session_phone(struct companion_session *s, const struct companion_phone *phone);

/**
 * @brief The phone has answered ask(), or will not. The next request may be asked for from here.
 *
 * @param s      The session.
 * @param token  As given to ask().
 * @param answer What it said, valid during the call.
 */
void companion_session_answered(struct companion_session *s, uint32_t token,
				const struct companion_answer *answer);

#ifdef __cplusplus
}
#endif

#endif /* COMPANION_PROTOCOL_H */
