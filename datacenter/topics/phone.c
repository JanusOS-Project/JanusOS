// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Phone topics.
 */
#include "datacenter/topics/phone.h"

#include "datacenter/fields.h"

static const struct dc_field link_fields[] = {
	DC_FIELD(struct dc_phone_link, state, DC_U8),
	DC_FIELD(struct dc_phone_link, platform, DC_U8),
	DC_FIELD(struct dc_phone_link, name, DC_STR),
};

static const struct dc_field features_fields[] = {
	DC_FIELD(struct dc_phone_features, ring, DC_U8),
	DC_FIELD(struct dc_phone_features, media, DC_U8),
	DC_FIELD(struct dc_phone_features, update, DC_BOOL),
};

static const struct dc_field pairing_fields[] = {
	DC_FIELD(struct dc_phone_pairing, state, DC_U8),
	DC_FIELD(struct dc_phone_pairing, number, DC_U32),
	DC_FIELD(struct dc_phone_pairing, until_ms, DC_U32),
};

static const struct dc_field reply_fields[] = {
	DC_FIELD(struct dc_phone_pair_reply, accept, DC_BOOL),
};

static const struct dc_field locate_fields[] = {
	DC_FIELD(struct dc_phone_locate, on, DC_BOOL),
	DC_FIELD(struct dc_phone_locate, until_ms, DC_U32),
};

static const struct dc_field find_fields[] = {
	DC_FIELD(struct dc_phone_find, seconds, DC_U8),
};

static const struct dc_field music_fields[] = {
	DC_FIELD(struct dc_phone_music, state, DC_U8),
	DC_FIELD(struct dc_phone_music, playing, DC_BOOL),
	DC_FIELD(struct dc_phone_music, can_next, DC_BOOL),
	DC_FIELD(struct dc_phone_music, can_prev, DC_BOOL),
	DC_FIELD(struct dc_phone_music, can_volume, DC_BOOL),
	DC_FIELD(struct dc_phone_music, volume, DC_U8),
	DC_FIELD(struct dc_phone_music, rate_percent, DC_U16),
	DC_FIELD(struct dc_phone_music, position_ms, DC_U32),
	DC_FIELD(struct dc_phone_music, at_ms, DC_U32),
	DC_FIELD(struct dc_phone_music, duration_ms, DC_U32),
	DC_FIELD(struct dc_phone_music, cover, DC_U32),
	DC_FIELD(struct dc_phone_music, title, DC_STR),
	DC_FIELD(struct dc_phone_music, artist, DC_STR),
	DC_FIELD(struct dc_phone_music, player, DC_STR),
	DC_FIELD(struct dc_phone_music, line, DC_STR),
};

static const struct dc_field music_ctl_fields[] = {
	DC_FIELD(struct dc_phone_music_ctl, action, DC_U8),
	DC_FIELD(struct dc_phone_music_ctl, value, DC_U8),
};

static const struct dc_field music_follow_fields[] = {
	DC_FIELD(struct dc_phone_music_follow, on, DC_BOOL),
};

static const struct dc_field cover_fields[] = {
	DC_FIELD(struct dc_phone_cover, id, DC_U32),
	DC_FIELD(struct dc_phone_cover, size, DC_U32),
};

DC_STATE_DEFINE(dc_phone_link, "phone/link", struct dc_phone_link, link_fields);
DC_STATE_DEFINE(dc_phone_features, "phone/features", struct dc_phone_features, features_fields);
DC_STATE_DEFINE(dc_phone_music, "phone/music", struct dc_phone_music, music_fields);
DC_STATE_DEFINE(dc_phone_pairing, "phone/pairing", struct dc_phone_pairing, pairing_fields);
DC_STATE_DEFINE(dc_phone_locate, "phone/locate", struct dc_phone_locate, locate_fields);
DC_COMMAND_DEFINE_FIELDS(dc_phone_pair_reply, "phone/pair_reply", struct dc_phone_pair_reply, 0,
			 reply_fields);
DC_COMMAND_DEFINE(dc_phone_forget, "phone/forget", 0, 0);
DC_COMMAND_DEFINE(dc_phone_locate_stop, "phone/locate_stop", 0, 0);
DC_COMMAND_DEFINE_FIELDS(dc_phone_find, "phone/find", struct dc_phone_find, 0, find_fields);
DC_COMMAND_DEFINE_FIELDS(dc_phone_music_ctl, "phone/music_ctl", struct dc_phone_music_ctl, 0,
			 music_ctl_fields);
DC_COMMAND_DEFINE_FIELDS(dc_phone_music_follow, "phone/music_follow", struct dc_phone_music_follow,
			 0, music_follow_fields);
DC_STATE_DEFINE(dc_phone_cover, "phone/cover", struct dc_phone_cover, cover_fields);
DC_QUERY_DEFINE(dc_phone_cover_read, "phone/cover_read", sizeof(struct dc_phone_cover_at));
