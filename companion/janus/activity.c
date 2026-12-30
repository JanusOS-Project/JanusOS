// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The activity service, 0x0003: today, and the history in pages as long as a message may be.
 */
#include "janus/session.h"

#include "companion/feature/activity.h"
#include "janus/companion/v1/activity.pb.h"

#include <pb_encode.h>

/* What follows the buckets in a page: covered_until, next and more, each with its tag */
#define TAIL_MAX (1 + 5 + 1 + 5 + 1 + 1)

enum jcp_status jcp_today_give(pb_ostream_t *out)
{
	struct feature_today t;
	jcp_Today today = jcp_Today_init_zero;

	if (feature_today(&t) != 0)
		return JCP_NOT_READY;
	today.day = t.day;
	today.has_steps = t.has_steps;
	today.steps = t.steps;
	today.has_step_goal = t.step_goal != 0;
	today.step_goal = t.step_goal;
	today.has_distance_m = t.has_distance;
	today.distance_m = t.distance_m;
	today.has_active_kcal = t.has_active;
	today.active_kcal = t.active_kcal;
	today.has_heart = t.has_bpm;
	today.heart.bpm = t.bpm;
	today.heart.measured_at = t.bpm_at;
	return jcp_encode(out, jcp_Today_fields, &today);
}

static enum jcp_status take_get_today(struct jcp_session *s, struct jcp_call *call,
				      pb_istream_t *in)
{
	(void)s;
	(void)call;
	return jcp_decode_empty(in) ? JCP_OK : JCP_INVALID;
}

static enum jcp_status give_today(const struct jcp_call *call, pb_ostream_t *out)
{
	(void)call;
	return jcp_today_give(out);
}

static enum jcp_status take_read(struct jcp_session *s, struct jcp_call *call, pb_istream_t *in)
{
	jcp_ReadHistoryRequest request;

	(void)s;
	if (!jcp_decode(in, jcp_ReadHistoryRequest_fields, &request))
		return JCP_INVALID;
	call->note.history.from = request.from;
	call->note.history.limit = request.limit;
	return JCP_OK;
}

/* A page that is being written */
struct page {
	struct feature_history history;
	uint32_t limit;
	jcp_ReadHistoryResponse response;
};

/*
 * The buckets, as many as fit. The fields are written in the order of their tags, so those behind
 * the buckets, which say where the page has ended, are set here before their turn.
 */
static bool give_buckets(pb_ostream_t *out, const pb_field_iter_t *field, void *const *arg)
{
	struct page *page = *arg;
	const struct feature_bucket *b;
	struct feature_history_end end;

	for (uint32_t n = 0; page->limit == 0 || n < page->limit; n++) {
		jcp_Bucket bucket = jcp_Bucket_init_zero;
		size_t size;

		b = feature_history_at(&page->history);
		if (b == NULL)
			break;
		bucket.start = b->start;
		bucket.steps = b->steps;
		bucket.utc_offset_min = b->utc_offset_min;
		/* Its tag and its length take a byte each */
		if (!pb_get_encoded_size(&size, jcp_Bucket_fields, &bucket) ||
		    out->bytes_written + 2 + size + TAIL_MAX > out->max_size)
			break;
		if (!pb_encode_tag_for_field(out, field) ||
		    !pb_encode_submessage(out, jcp_Bucket_fields, &bucket))
			return false;
		feature_history_step(&page->history);
	}
	feature_history_end(&page->history, &end);
	page->response.covered_until = end.covered_until;
	page->response.next = end.next;
	page->response.more = end.more;
	return true;
}

static enum jcp_status give_history(const struct jcp_call *call, pb_ostream_t *out)
{
	struct page page = { .limit = call->note.history.limit };

	if (feature_history_begin(&page.history, call->note.history.from) != 0)
		return JCP_NOT_READY;
	page.response.history_id = page.history.id;
	page.response.bucket_s = FEATURE_BUCKET_S;
	page.response.buckets.funcs.encode = give_buckets;
	page.response.buckets.arg = &page;
	return jcp_encode(out, jcp_ReadHistoryResponse_fields, &page.response);
}

const struct jcp_method jcp_activity_methods[] = {
	{ JCP_ACTIVITY, 1, take_get_today, give_today, NULL },
	{ JCP_ACTIVITY, 2, take_read, give_history, NULL },
	{ 0 },
};
