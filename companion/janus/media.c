// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The media service, 0x0011, which both sides serve: the phone says what it plays, and the watch
 * asks it to do something with that, to say more, and for a cover, which goes by channel 1.
 */
#include "janus/session.h"

#include "companion/feature/media.h"
#include "janus/companion/v1/media.pb.h"

#include <errno.h>

#include <pb_decode.h>

/*
 * The longest piece of a cover: its message has the header, the total with its number, and the
 * piece's own number and length besides. The schema has a limit too
 */
#define PIECE_FITS (CONFIG_JANUS_COMPANION_MESSAGE_MAX - JCP_HEADER - 6 - 4)
#define PIECE_MAX  (PIECE_FITS < 4000 ? PIECE_FITS : 4000)

/* ---------------------------------------------------------------- the phone asks */

static enum jcp_status take_state(struct jcp_session *s, struct jcp_call *call, pb_istream_t *in)
{
	jcp_MediaState state;
	struct feature_media media;
	int rc;

	(void)call;
	if (!jcp_decode(in, jcp_MediaState_fields, &state))
		return JCP_INVALID;
	media = (struct feature_media){
		.playing = state.playing,
		.can_next = state.can_next,
		.can_previous = state.can_previous,
		.has_volume = state.has_volume,
		.volume = state.volume,
		.position_ms = state.position_ms,
		.duration_ms = state.duration_ms,
		.rate_percent = state.rate_percent,
		.cover = state.cover,
		.title = state.title,
		.artist = state.artist,
		.player = state.player,
		.line = state.line,
	};
	switch (state.status) {
	case jcp_MEDIA_STATUS_NOT_ALLOWED:
		media.status = FEATURE_MEDIA_NOT_ALLOWED;
		break;
	case jcp_MEDIA_STATUS_NOTHING:
		media.status = FEATURE_MEDIA_NOTHING;
		break;
	case jcp_MEDIA_STATUS_TRACK:
		media.status = FEATURE_MEDIA_TRACK;
		break;
	default:
		/* None, or one of a later version, which counts as none */
		return JCP_INVALID;
	}
	rc = feature_media_set(s->host, &media);
	return rc == 0 ? JCP_OK : rc == -EBUSY ? JCP_BUSY : JCP_INVALID;
}

const struct jcp_method jcp_media_methods[] = {
	{ JCP_MEDIA, 1, take_state, NULL, NULL },
	{ 0 },
};

/* ---------------------------------------------------------------- the watch asks */

static enum jcp_status give_command(const struct companion_request *r, pb_ostream_t *out)
{
	static const jcp_MediaAction actions[] = {
		[COMPANION_MEDIA_PLAY] = jcp_MEDIA_ACTION_PLAY,
		[COMPANION_MEDIA_PAUSE] = jcp_MEDIA_ACTION_PAUSE,
		[COMPANION_MEDIA_NEXT] = jcp_MEDIA_ACTION_NEXT,
		[COMPANION_MEDIA_PREVIOUS] = jcp_MEDIA_ACTION_PREVIOUS,
		[COMPANION_MEDIA_VOLUME] = jcp_MEDIA_ACTION_VOLUME,
	};
	const jcp_MediaCommand command = {
		.action = actions[r->media.action],
		.value = r->media.volume,
	};

	return jcp_encode(out, jcp_MediaCommand_fields, &command);
}

static enum jcp_status give_follow(const struct companion_request *r, pb_ostream_t *out)
{
	const jcp_FollowRequest follow = {
		.on = r->follow.on,
		.cover_edge = r->follow.cover_edge,
		.cover_bytes = r->follow.cover_bytes,
	};

	return jcp_encode(out, jcp_FollowRequest_fields, &follow);
}

static uint32_t piece_size(const struct companion_request *r)
{
	return r->cover.size < PIECE_MAX ? r->cover.size : PIECE_MAX;
}

static enum jcp_status give_cover(const struct companion_request *r, pb_ostream_t *out)
{
	const jcp_ReadCoverRequest request = {
		.cover = r->cover.cover,
		.offset = r->cover.offset,
		.size = piece_size(r),
	};

	return jcp_encode(out, jcp_ReadCoverRequest_fields, &request);
}

/* Where a piece goes, and how much of it has come */
struct piece {
	uint8_t *into;
	uint32_t room, len;
};

/* Straight into its place. More than was asked for is no answer */
static bool take_data(pb_istream_t *in, const pb_field_iter_t *field, void **arg)
{
	struct piece *piece = *arg;

	(void)field;
	if (in->bytes_left > piece->room)
		return false;
	piece->len = (uint32_t)in->bytes_left;
	return pb_read(in, piece->into, in->bytes_left);
}

static bool take_cover(const struct companion_request *r, pb_istream_t *in,
		       struct companion_answer *answer)
{
	struct piece piece = { .into = r->cover.into, .room = piece_size(r) };
	jcp_ReadCoverResponse response = jcp_ReadCoverResponse_init_zero;

	response.data.funcs.decode = take_data;
	response.data.arg = &piece;
	if (!pb_decode_ex(in, jcp_ReadCoverResponse_fields, &response, PB_DECODE_NOINIT))
		return false;
	answer->total = response.total;
	answer->len = piece.len;
	return true;
}

const struct jcp_question jcp_media_command = { JCP_MEDIA, 2, 0, give_command, NULL };
const struct jcp_question jcp_media_follow = { JCP_MEDIA, 3, 0, give_follow, NULL };
const struct jcp_question jcp_media_cover = { JCP_MEDIA, 4, 1, give_cover, take_cover };
