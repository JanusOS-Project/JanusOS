// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The day's activity and its history, from the health service. The history is read a few buckets at
 * a time, so that a walk through all of it needs no memory to speak of.
 */
#include "companion/feature/activity.h"

#include "host/host.h"

#include "datacenter/topics/health.h"
#include "datacenter/topics/settings.h"
#include "datacenter/topics/time.h"

#include <errno.h>
#include <string.h>

_Static_assert(FEATURE_BUCKET_S == DC_HEALTH_BUCKET_S, "the length of a bucket");

int feature_today(struct feature_today *out)
{
	struct dc_settings_health settings;
	struct dc_health_steps steps;
	struct dc_time_clock clock;
	struct dc_health_hr hr;

	if (dc_read(&dc_time_clock, &clock, sizeof(clock)) != DC_OK)
		return -EAGAIN;
	memset(out, 0, sizeof(*out));
	out->day = clock.year * 10000u + clock.month * 100u + clock.day;
	if (dc_read(&dc_settings_health, &settings, sizeof(settings)) == DC_OK)
		out->step_goal = settings.step_goal;
	if (dc_read(&dc_health_steps, &steps, sizeof(steps)) == DC_OK) {
		out->has_steps = true;
		out->steps = steps.steps;
		/* The service has these at 0 while nothing measures them */
		out->has_distance = steps.meters != 0;
		out->distance_m = steps.meters;
		out->has_active = steps.kcal != 0;
		out->active_kcal = steps.kcal;
	}
	/* One from before the watch had a clock is of no known time */
	if (dc_read(&dc_health_hr, &hr, sizeof(hr)) == DC_OK && hr.bpm != 0 && hr.at != 0) {
		out->has_bpm = true;
		out->bpm = hr.bpm;
		out->bpm_at = hr.at;
	}
	return 0;
}

/* The next buckets, from a moment on */
static int read_ahead(struct feature_history *h, uint32_t from)
{
	struct {
		struct dc_health_history head;
		struct dc_health_bucket buckets[DC_ARRAY_SIZE(h->ahead)];
	} page;

	if (dc_query(&dc_health_history, &from, sizeof(from), &page, sizeof(page), NULL) != DC_OK)
		return -EAGAIN;
	h->at = 0;
	h->count = 0;
	for (; h->count < page.head.count && h->count < DC_ARRAY_SIZE(h->ahead); h->count++) {
		h->ahead[h->count] = (struct feature_bucket){
			.start = page.buckets[h->count].start,
			.steps = page.buckets[h->count].steps,
			.utc_offset_min = page.buckets[h->count].utc_offset_min,
		};
	}
	h->id = page.head.id;
	h->covered_until = page.head.covered_until;
	h->next = page.head.next;
	h->more = page.head.more != 0;
	return 0;
}

int feature_history_begin(struct feature_history *h, uint32_t from)
{
	memset(h, 0, sizeof(*h));
	return read_ahead(h, from);
}

const struct feature_bucket *feature_history_at(const struct feature_history *h)
{
	return h->at < h->count ? &h->ahead[h->at] : NULL;
}

void feature_history_step(struct feature_history *h)
{
	uint32_t from = h->next;

	if (h->at < h->count)
		h->at++;
	/* If that fails now, the walk ends here, and says that there is more */
	if (h->at == h->count && h->more)
		(void)read_ahead(h, from);
}

void feature_history_end(const struct feature_history *h, struct feature_history_end *end)
{
	const struct feature_bucket *b = feature_history_at(h);

	end->more = b != NULL || h->more;
	end->next = b != NULL ? b->start : h->next;
	end->covered_until = b != NULL ? b->start : h->covered_until;
}
