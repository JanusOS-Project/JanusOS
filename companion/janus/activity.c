// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The activity service, 0x0003: today, and the histories of the steps and of the heart rate in
 * pages as long as a message may be.
 */
#include "janus/session.h"

#include "companion/feature/activity.h"
#include "janus/companion/v1/activity.pb.h"

#include <errno.h>
#include <pb_encode.h>

/* What follows the buckets in a page: covered_until, next and more, each with its tag */
#define TAIL_MAX (1 + 5 + 1 + 5 + 1 + 1)
/* And the resting rates, each with its tag and length and its two numbers with theirs */
#define HEART_TAIL_MAX (TAIL_MAX + FEATURE_RESTING_MAX * (1 + 1 + 1 + 5 + 1 + 2))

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
	union {
		jcp_ReadHistoryResponse steps;
		jcp_ReadHeartHistoryResponse heart;
	};
};

/* A bucket, in the field that the page has for them */
static bool give_steps(pb_ostream_t *out, const struct feature_bucket *b)
{
	const jcp_Bucket bucket = {
		.start = b->start,
		.steps = b->steps,
		.utc_offset_min = b->utc_offset_min,
	};

	return pb_encode_submessage(out, jcp_Bucket_fields, &bucket);
}

static bool give_heart(pb_ostream_t *out, const struct feature_bucket *b)
{
	const jcp_HeartBucket bucket = {
		.start = b->start,
		.utc_offset_min = b->utc_offset_min,
		.low = b->heart.low,
		.high = b->heart.high,
		.mean = b->heart.mean,
		.count = b->heart.count,
		.has_resting = b->heart.resting != 0,
		.resting = b->heart.resting,
	};

	return pb_encode_submessage(out, jcp_HeartBucket_fields, &bucket);
}

/* The buckets, as many as fit before the tail of the page, and where that leaves the walk */
static bool give_buckets(pb_ostream_t *out, const pb_field_iter_t *field, struct page *page,
			 bool (*give)(pb_ostream_t *out, const struct feature_bucket *b),
			 size_t tail, struct feature_history_end *end)
{
	const struct feature_bucket *b;

	for (uint32_t n = 0; page->limit == 0 || n < page->limit; n++) {
		pb_ostream_t size = PB_OSTREAM_SIZING;

		b = feature_history_at(&page->history);
		if (b == NULL)
			break;
		/* With its length, to which its tag adds a byte */
		if (!give(&size, b) ||
		    out->bytes_written + 1 + size.bytes_written + tail > out->max_size)
			break;
		if (!pb_encode_tag_for_field(out, field) || !give(out, b))
			return false;
		feature_history_step(&page->history);
	}
	feature_history_end(&page->history, end);
	return true;
}

/*
 * The fields are written in the order of their tags, so those behind the buckets, which say where
 * the page has ended, are set here before their turn.
 */
static bool give_steps_buckets(pb_ostream_t *out, const pb_field_iter_t *field, void *const *arg)
{
	struct page *page = *arg;
	struct feature_history_end end;

	if (!give_buckets(out, field, page, give_steps, TAIL_MAX, &end))
		return false;
	page->steps.covered_until = end.covered_until;
	page->steps.next = end.next;
	page->steps.more = end.more;
	return true;
}

static bool give_heart_buckets(pb_ostream_t *out, const pb_field_iter_t *field, void *const *arg)
{
	struct feature_resting resting[FEATURE_RESTING_MAX];
	struct page *page = *arg;
	struct feature_history_end end;
	unsigned int count;

	_Static_assert(sizeof(page->heart.resting) / sizeof(page->heart.resting[0]) ==
			       FEATURE_RESTING_MAX,
		       "a place for each");
	if (!give_buckets(out, field, page, give_heart, HEART_TAIL_MAX, &end))
		return false;
	page->heart.covered_until = end.covered_until;
	page->heart.next = end.next;
	page->heart.more = end.more;
	/* Once, and then what the buckets that the phone has now lead to */
	count = end.more ? 0 : feature_resting(resting);
	for (unsigned int i = 0; i < count; i++) {
		page->heart.resting[i].day = resting[i].day;
		page->heart.resting[i].bpm = resting[i].bpm;
	}
	page->heart.resting_count = (pb_size_t)count;
	return true;
}

static enum jcp_status give_history(const struct jcp_call *call, pb_ostream_t *out)
{
	struct page page = { .limit = call->note.history.limit };

	if (feature_history_begin(&page.history, call->note.history.from) != 0)
		return JCP_NOT_READY;
	page.steps = (jcp_ReadHistoryResponse){
		.history_id = page.history.id,
		.bucket_s = FEATURE_BUCKET_S,
		.buckets = { .funcs.encode = give_steps_buckets, .arg = &page },
	};
	return jcp_encode(out, jcp_ReadHistoryResponse_fields, &page.steps);
}

static enum jcp_status give_heart_history(const struct jcp_call *call, pb_ostream_t *out)
{
	struct page page = { .limit = call->note.history.limit };
	int rc = feature_heart_begin(&page.history, call->note.history.from);

	if (rc != 0)
		return rc == -ENODEV ? JCP_NOT_FOUND : JCP_NOT_READY;
	page.heart = (jcp_ReadHeartHistoryResponse){
		.history_id = page.history.id,
		.bucket_s = FEATURE_BUCKET_S,
		.buckets = { .funcs.encode = give_heart_buckets, .arg = &page },
	};
	return jcp_encode(out, jcp_ReadHeartHistoryResponse_fields, &page.heart);
}

const struct jcp_method jcp_activity_methods[] = {
	{ JCP_ACTIVITY, 1, take_get_today, give_today, NULL },
	{ JCP_ACTIVITY, 2, take_read, give_history, NULL },
	{ JCP_ACTIVITY, 3, take_read, give_heart_history, NULL },
	{ 0 },
};
