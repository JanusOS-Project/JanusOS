// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Where in a track the phone is (position.h).
 */
#include "position.h"

#include <stdio.h>

static bool moves(const struct dc_phone_music *music)
{
	return music->state == DC_MUSIC_TRACK && music->playing && music->rate_percent > 0;
}

/* The end of a track, or as far as a position goes in one without */
static uint32_t end_of(const struct dc_phone_music *music)
{
	return music->duration_ms != 0 ? music->duration_ms : UINT32_MAX;
}

uint32_t position_at(const struct dc_phone_music *music, uint32_t now_ms)
{
	uint64_t at = music->position_ms;
	/* The uptime wraps, and the moment may still be to come */
	int32_t gone = (int32_t)(now_ms - music->at_ms);

	if (moves(music) && gone > 0)
		at += (uint64_t)gone * music->rate_percent / 100;
	return at < end_of(music) ? (uint32_t)at : end_of(music);
}

uint32_t position_next(const struct dc_phone_music *music, uint32_t now_ms)
{
	uint32_t at = position_at(music, now_ms), next = 1000 - at % 1000;
	int32_t ahead = (int32_t)(music->at_ms - now_ms);

	if (!moves(music) || at >= end_of(music) || next > end_of(music) - at)
		return 0;
	/* Rounded up, so that it is there by then */
	next = (next * 100 + music->rate_percent - 1) / music->rate_percent;
	return ahead > 0 ? next + (uint32_t)ahead : next;
}

void position_text(char *text, size_t size, uint32_t seconds)
{
	unsigned int h = seconds / 3600, m = seconds / 60 % 60, s = seconds % 60;

	if (h > 0)
		snprintf(text, size, "%u:%02u:%02u", h, m, s);
	else
		snprintf(text, size, "%u:%02u", m, s);
}
