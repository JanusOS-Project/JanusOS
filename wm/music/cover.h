/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Which pictures the player has: the page's elements "music.cover" and "music.ground"
 * (gui/picture.h). They are made on a thread of their own (art.h) and handed over whole. GUI thread
 * only.
 */
#ifndef JANUS_WM_MUSIC_COVER_H
#define JANUS_WM_MUSIC_COVER_H

#include "datacenter/datacenter.h"

#include <stdbool.h>
#include <stdint.h>

/* The thread's word that a job is over. It is the surface's, as the data center has to know it */
extern const struct dc_topic music_art;

/* How long a track may be without its cover before it has a note instead, in ms */
#define COVER_WAIT_MS 3000

/* Begin and end to show pictures. 0, or -1 without memory */
int cover_enter(void);
void cover_leave(void);

/* There is a track, whose cover is the one of this number, 0 for none; or there is no track */
void cover_track(bool track, uint32_t id);

/* The screen is lit, or dark: a cover that does not come has its time in the light alone */
void cover_lit(bool lit);

#endif /* JANUS_WM_MUSIC_COVER_H */
