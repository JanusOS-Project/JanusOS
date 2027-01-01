/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief What the phone plays (docs/architecture/now-playing.md). On the companion's thread only.
 *
 * The phone says it here. What the watch wants of it, a command, a cover, or to hear more, the
 * feature asks for by host_ask().
 */
#ifndef COMPANION_FEATURE_MEDIA_H
#define COMPANION_FEATURE_MEDIA_H

#include "companion/protocol.h"

#include <stdbool.h>
#include <stdint.h>

/** @brief What there is to play. */
enum feature_media_status {
	FEATURE_MEDIA_NOT_ALLOWED, /**< The phone's user has not let the app see what plays. */
	FEATURE_MEDIA_NOTHING, /**< Nothing plays and nothing is ready to. */
	FEATURE_MEDIA_TRACK, /**< There is a track, playing or paused. */
};

/** @brief The whole state. Everything but status only counts with a track. */
struct feature_media {
	/** An enum feature_media_status. */
	enum feature_media_status status;
	/** It plays. */
	bool playing;
	/** There is a track to go to, and one to go back to. */
	bool can_next, can_previous;
	/** Whether the phone lets volume be set, and says what it is. */
	bool has_volume;
	/** 0 to 100. */
	uint32_t volume;
	/** Where the track is now. */
	uint32_t position_ms;
	/** Its length, 0 if that is not known or it has no end. */
	uint32_t duration_ms;
	/** How fast it goes on while playing, in percent of real time. 0 is 100. */
	uint32_t rate_percent;
	/** The number of its cover, by which the phone gives it. 0 without one. */
	uint32_t cover;
	/**
	 * Texts, NUL-terminated, as the phone has them: they are cleaned and cut here. None is
	 * NULL. line is the line of the lyrics that is sung now.
	 */
	const char *title, *artist, *player, *line;
};

/**
 * @brief Take what the phone plays now.
 *
 * With two phones in session it is the one that was there first.
 *
 * @param s     The session of the phone.
 * @param media All of its state, which is copied.
 * @retval 0       Taken.
 * @retval -EINVAL A value is out of range. Nothing has changed.
 * @retval -EBUSY  Another session says what plays.
 */
int feature_media_set(struct companion_session *s, const struct feature_media *media);

#endif /* COMPANION_FEATURE_MEDIA_H */
