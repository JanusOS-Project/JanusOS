/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Where in a track the phone is. It said so once, for a moment of the watch's uptime, and
 * everything here follows from that and the uptime now: nothing is counted or kept.
 */
#ifndef JANUS_WM_MUSIC_POSITION_H
#define JANUS_WM_MUSIC_POSITION_H

#include "datacenter/topics/phone.h"

#include <stddef.h>
#include <stdint.h>

/* In ms, between the beginning and the end of the track, if it has one */
uint32_t position_at(const struct dc_phone_music *music, uint32_t now_ms);

/* The ms until the position is in its next whole second. 0 if it stays where it is */
uint32_t position_next(const struct dc_phone_music *music, uint32_t now_ms);

/* A time as "0:07", "12:34" or "1:02:03" */
void position_text(char *text, size_t size, uint32_t seconds);

#endif /* JANUS_WM_MUSIC_POSITION_H */
