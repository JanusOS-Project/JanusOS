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
_Static_assert(FEATURE_RESTING_MAX == DC_HR_DAYS, "the days of the resting rate");

bool feature_has_heart(void)
{
	struct dc_health_hr_measure m;

	/* It has a value on a watch with the sensor, whatever the value is, and on no other */
	return dc_read(&dc_health_hr_measure, &m, sizeof(m)) == DC_OK;
}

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

static struct feature_bucket of_steps(const struct dc_health_bucket *b)
{
	return (struct feature_bucket){
		.start = b->start,
		.steps = b->steps,
		.utc_offset_min = b->utc_offset_min,
	};
}

static struct feature_bucket of_heart(const struct dc_health_hr_bucket *b)
{
	return (struct feature_bucket){
		.start = b->start,
		.heart = { .low = b->low,
			   .high = b->high,
			   .mean = b->mean,
			   .resting = b->rest,
			   .count = b->count },
		.utc_offset_min = b->utc_offset_min,
	};
}

/* The next buckets, from a moment on */
static int read_ahead(struct feature_history *h, uint32_t from)
{
	struct {
		struct dc_health_history head;
		union {
			struct dc_health_bucket steps[DC_ARRAY_SIZE(h->ahead)];
			struct dc_health_hr_bucket heart[DC_ARRAY_SIZE(h->ahead)];
		};
	} page;
	const struct dc_topic *t = h->heart ? &dc_health_hr_history : &dc_health_history;
	size_t size = sizeof(page.head) + (h->heart ? sizeof(page.heart) : sizeof(page.steps));

	if (dc_query(t, &from, sizeof(from), &page, size, NULL) != DC_OK)
		return -EAGAIN;
	h->at = 0;
	h->count = 0;
	for (; h->count < page.head.count && h->count < DC_ARRAY_SIZE(h->ahead); h->count++) {
		h->ahead[h->count] = h->heart ? of_heart(&page.heart[h->count]) :
						of_steps(&page.steps[h->count]);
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

int feature_heart_begin(struct feature_history *h, uint32_t from)
{
	if (!feature_has_heart())
		return -ENODEV;
	memset(h, 0, sizeof(*h));
	h->heart = true;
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

/* The day before one, both as year * 10000 + month * 100 + day */
static uint32_t day_before(uint32_t day)
{
	static const uint8_t lengths[] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
	uint32_t year = day / 10000, month = day / 100 % 100;

	if (day % 100 > 1)
		return day - 1;
	if (month <= 1)
		return (year - 1) * 10000 + 1231;
	month--;
	day = lengths[month - 1];
	if (month == 2 && year % 4 == 0 && (year % 100 != 0 || year % 400 == 0))
		day++;
	return year * 10000 + month * 100 + day;
}

unsigned int feature_resting(struct feature_resting out[FEATURE_RESTING_MAX])
{
	struct dc_health_hr_day d;
	unsigned int count = 0;
	uint32_t day;

	if (dc_read(&dc_health_hr_day, &d, sizeof(d)) != DC_OK)
		return 0;
	day = d.day;
	for (size_t i = 0; i < DC_HR_DAYS; i++, day = day_before(day)) {
		if (d.resting[i] != 0)
			out[count++] = (struct feature_resting){ .day = day, .bpm = d.resting[i] };
	}
	return count;
}
