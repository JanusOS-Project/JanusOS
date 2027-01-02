// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The heart rate for a phone: first on a watch without the sensor, as this one is, where there is
 * nothing of it; then the tests publish what the health service does on a watch that has one, and
 * give its history. And a phone that knows the activity service in version 1 alone.
 *
 * With CONFIG_JANUS_HEART (testcase.yaml, janus.companion.heart) nobody gives anything: the
 * simulated sensor's pulse goes through the health service to the phone.
 */
#include "harness.h"
#include "phone.h"

#include "datacenter/topics/health.h"
#include "datacenter/topics/settings.h"
#include "datacenter/topics/system.h"
#include "datacenter/topics/time.h"
#ifdef CONFIG_JANUS_HEART
#include "janus/drivers/sim_pulse.h"
#endif

#include <pb_decode.h>
#include <pb_encode.h>

#include <stdlib.h>
#include <string.h>

enum {
	OK = 0,
	NOT_READY = 3,
	NOT_FOUND = 8,
};
enum {
	ACTIVITY = 3,
	SETTINGS = 4,
};

/* 2027-03-02 00:00 UTC */
#define BEGIN 1803945600u
#define MOST  300

/* ---------------------------------------------------------------- the health service's part */

static struct {
	/* It has one, and a history */
	bool sensor, known;
	struct dc_health_hr_bucket b[MOST];
	size_t count;
} s_watch;

int __real_dc_query(const struct dc_topic *q, const void *key, size_t key_size, void *buf,
		    size_t size, size_t *len);
int __wrap_dc_query(const struct dc_topic *q, const void *key, size_t key_size, void *buf,
		    size_t size, size_t *len);

static int heart_history(const void *key, void *buf, size_t size)
{
	struct dc_health_history head = { .id = 77 };
	uint8_t *out = buf;
	size_t room, place = 0;
	uint32_t from;

	if (!s_watch.known)
		return DC_ENODATA;
	memcpy(&from, key, sizeof(from));
	if (size < sizeof(head) + sizeof(s_watch.b[0]))
		return DC_EINVAL;
	room = (size - sizeof(head)) / sizeof(s_watch.b[0]);
	while (place < s_watch.count && s_watch.b[place].start < from)
		place++;
	head.more = s_watch.count - place > room;
	head.count = (uint16_t)(head.more ? room : s_watch.count - place);
	memcpy(out + sizeof(head), &s_watch.b[place], head.count * sizeof(s_watch.b[0]));
	head.next = head.more ? s_watch.b[place + head.count].start : BEGIN + MOST * 2 * 900;
	head.covered_until = head.more ? head.next : head.next + 77;
	memcpy(out, &head, sizeof(head));
	return DC_OK;
}

/* A query has one provider, the health service: what it says of the heart rate is this */
int __wrap_dc_query(const struct dc_topic *q, const void *key, size_t key_size, void *buf,
		    size_t size, size_t *len)
{
	if (q == &dc_health_hr_history && s_watch.sensor)
		return heart_history(key, buf, size);
	return __real_dc_query(q, key, key_size, buf, size, len);
}

/* So many quarters, not every one of the time, with values of every length in bytes */
static void fill(size_t count)
{
	s_watch.count = count;
	for (size_t i = 0; i < count; i++) {
		s_watch.b[i] = (struct dc_health_hr_bucket){
			.start = BEGIN + (uint32_t)(i + i / 7) * 900,
			.utc_offset_min = (int16_t)(i % 3 == 0 ? 480 : -210),
			.low = (uint8_t)(40 + i % 50),
			.high = (uint8_t)(100 + i % 150),
			.mean = (uint8_t)(90 + i % 60),
			.rest = (uint8_t)(i % 4 == 0 ? 0 : 41 + i % 50),
			.count = (uint16_t)(1 + i % 15),
		};
	}
	s_watch.known = true;
}

static void publish_day(uint32_t day, const uint8_t resting[DC_HR_DAYS])
{
	struct dc_health_hr_day d;

	memset(&d, 0, sizeof(d));
	d.day = day;
	memcpy(d.resting, resting, sizeof(d.resting));
	CHECK_EQ(dc_publish(&dc_health_hr_day, &d, sizeof(d)), DC_OK);
}

/* ---------------------------------------------------------------- the phone's */

/* One page. Its status, or -1 without an answer */
static int read_heart(uint32_t from, uint32_t limit, unsigned int channel,
		      jcp_ReadHeartHistoryResponse *r, jcp_HeartBucket *out, size_t max,
		      size_t *count)
{
	static uint16_t id = 45000;
	const jcp_ReadHistoryRequest request = { .from = from, .limit = limit };
	const struct vector_header h = { REQUEST, 0, ACTIVITY, 3, ++id };
	uint8_t bytes[16];
	pb_ostream_t s = pb_ostream_from_buffer(bytes, sizeof(bytes));
	const struct phone_message *m;

	*count = 0;
	CHECK(pb_encode(&s, jcp_ReadHistoryRequest_fields, &request));
	phone_send(channel, &h, bytes, s.bytes_written);
	m = phone_answer(id, 5000);
	if (m == NULL)
		return -1;
	CHECK_EQ(m->channel, channel);
	CHECK(m->len + 8 <= (channel == 0 ? 1024u : CONFIG_JANUS_COMPANION_MESSAGE_MAX));
	CHECK(m->len + 8 <= phone.max_message);
	if (m->status == OK)
		CHECK(phone_decode_heart(m->payload, m->len, r, out, max, count));
	return m->status;
}

/* All of it, page by page: each bucket as the watch has it, and the resting rates at the end */
static unsigned int copy_all(uint32_t limit, unsigned int channel, size_t resting)
{
	static jcp_HeartBucket page[MOST];
	jcp_ReadHeartHistoryResponse r;
	unsigned int pages = 0;
	int before = test_failures;
	uint32_t from = 0;
	size_t at = 0, count;

	do {
		CHECK_EQ(read_heart(from, limit, channel, &r, page, MOST, &count), OK);
		pages++;
		CHECK_EQ(r.history_id, 77);
		CHECK_EQ(r.bucket_s, 900);
		CHECK(limit == 0 || count <= limit);
		CHECK(count > 0 || !r.more);
		for (size_t i = 0; i < count && at < s_watch.count; i++, at++) {
			const struct dc_health_hr_bucket *b = &s_watch.b[at];

			CHECK_EQ(page[i].start, b->start);
			CHECK_EQ(page[i].utc_offset_min, b->utc_offset_min);
			CHECK_EQ(page[i].low, b->low);
			CHECK_EQ(page[i].high, b->high);
			CHECK_EQ(page[i].mean, b->mean);
			CHECK_EQ(page[i].count, b->count);
			CHECK_EQ(page[i].has_resting, b->rest != 0);
			CHECK_EQ(page[i].resting, b->rest);
		}
		/* With the last page, and with no other */
		CHECK_EQ(r.resting_count, r.more ? 0 : resting);
		if (r.more)
			CHECK(r.next > from && r.covered_until == r.next);
		else
			CHECK_EQ(r.covered_until, r.next + 77);
		from = r.next;
	} while (r.more && test_failures == before);
	CHECK_EQ(at, s_watch.count);
	return pages;
}

static jcp_GetSettingsResponse s_got;

static const jcp_Settings *get_settings(void)
{
	CHECK_EQ(phone_call(SETTINGS, 1, NULL, NULL, jcp_GetSettingsResponse_fields, &s_got), OK);
	return &s_got.settings;
}

static int set_heart(bool on, jcp_Settings *response)
{
	jcp_Settings s = jcp_Settings_init_zero;

	s.has_heart = true;
	s.heart.has_on = true;
	s.heart.on = on;
	return phone_call(SETTINGS, 2, jcp_Settings_fields, &s, jcp_Settings_fields, response);
}

static bool heart_is(uint8_t on)
{
	struct dc_settings_heart h;

	return dc_read(&dc_settings_heart, &h, sizeof(h)) == DC_OK && h.on == on;
}

/* ---------------------------------------------------------------- the groups */

/* Before the group that makes this a watch with the sensor: nothing of a heart rate anywhere */
void test_heart_none(void)
{
	jcp_ReadHeartHistoryResponse r;
	jcp_HeartBucket b[1];
	jcp_Settings s;
	jcp_Today today;
	size_t count;

	phone_hello();
	CHECK_EQ(read_heart(0, 0, 1, &r, b, 1, &count), NOT_FOUND);
	CHECK_EQ(phone_call(ACTIVITY, 1, NULL, NULL, jcp_Today_fields, &today), OK);
	CHECK(!today.has_heart);
	CHECK(!get_settings()->has_heart);
	/* To set it changes nothing, as with a field that the watch does not know */
	CHECK_EQ(set_heart(false, &s), OK);
	CHECK(!s.has_heart && s.has_haptics);
	CHECK(heart_is(1));
	phone_leave();
}

void test_heart_history(void)
{
	static const uint8_t week[DC_HR_DAYS] = { 57, 58, 59, 60, 61, 62, 255 };
	static const uint8_t gaps[DC_HR_DAYS] = { 0, 61, 0, 0, 55, 0, 49 };
	static const uint8_t none[DC_HR_DAYS] = { 0 };
	static const struct {
		uint32_t day, second, last;
	} edges[] = {
		{ 20270302, 20270301, 20270224 },
		{ 20280301, 20280229, 20280224 },
		{ 20270104, 20270103, 20261229 },
		{ 20270801, 20270731, 20270726 },
	};
	const struct dc_health_hr_measure idle = { .state = DC_HR_IDLE };
	jcp_ReadHeartHistoryResponse r;
	jcp_HeartBucket b[4];
	size_t count;

	s_watch.sensor = true;
	CHECK_EQ(dc_publish(&dc_health_hr_measure, &idle, sizeof(idle)), DC_OK);
	phone_hello();
	/* The sensor is there, and nobody has set the clock */
	CHECK_EQ(read_heart(0, 0, 1, &r, b, 4, &count), NOT_READY);
	/* Nothing measured yet */
	fill(0);
	CHECK_EQ(copy_all(0, 1, 0), 1);

	publish_day(20270302, week);
	fill(MOST);
	CHECK(copy_all(0, 1, DC_HR_DAYS) > 1);
	CHECK_EQ(copy_all(7, 1, DC_HR_DAYS), (MOST + 6) / 7);
	copy_all(0, 0, DC_HR_DAYS);
	phone_leave();

	/* However full the last page is, its end has room */
	phone.max_message = 1024;
	phone_hello();
	for (size_t n = 20; n < 90; n++) {
		fill(n);
		copy_all(0, 1, DC_HR_DAYS);
	}

	/* The days, over the ends of months and years; one without a rate is left out */
	fill(1);
	for (size_t i = 0; i < DC_ARRAY_SIZE(edges); i++) {
		publish_day(edges[i].day, week);
		CHECK_EQ(read_heart(0, 0, 1, &r, b, 4, &count), OK);
		CHECK_EQ(r.resting_count, 7);
		CHECK_EQ(r.resting[0].day, edges[i].day);
		CHECK_EQ(r.resting[0].bpm, 57);
		CHECK_EQ(r.resting[1].day, edges[i].second);
		CHECK_EQ(r.resting[6].day, edges[i].last);
		CHECK_EQ(r.resting[6].bpm, 255);
	}
	publish_day(20270302, gaps);
	CHECK_EQ(read_heart(0, 0, 1, &r, b, 4, &count), OK);
	CHECK_EQ(r.resting_count, 3);
	CHECK(r.resting[0].day == 20270301 && r.resting[0].bpm == 61);
	CHECK(r.resting[1].day == 20270226 && r.resting[1].bpm == 55);
	CHECK(r.resting[2].day == 20270224 && r.resting[2].bpm == 49);
	publish_day(20270302, none);
	CHECK_EQ(copy_all(0, 1, 0), 1);
	phone_leave();
}

void test_heart_today(void)
{
	struct dc_health_hr hr = { .bpm = 64, .confidence = 90 };
	jcp_Today today;

	phone_hello();
	/* Of no known time, as before anybody has set the clock */
	CHECK_EQ(dc_publish(&dc_health_hr, &hr, sizeof(hr)), DC_OK);
	CHECK_EQ(phone_call(ACTIVITY, 1, NULL, NULL, jcp_Today_fields, &today), OK);
	CHECK(!today.has_heart);
	hr.at = BEGIN;
	CHECK_EQ(dc_publish(&dc_health_hr, &hr, sizeof(hr)), DC_OK);
	CHECK_EQ(phone_call(ACTIVITY, 1, NULL, NULL, jcp_Today_fields, &today), OK);
	CHECK(today.has_heart);
	CHECK_EQ(today.heart.bpm, 64);
	CHECK_EQ(today.heart.measured_at, BEGIN);
	phone_leave();
}

void test_heart_setting(void)
{
	jcp_Settings s;

	phone_hello();
	CHECK(get_settings()->has_heart && s_got.settings.heart.has_on && s_got.settings.heart.on);
	CHECK_EQ(set_heart(false, &s), OK);
	CHECK(s.has_heart && s.heart.has_on && !s.heart.on);
	CHECK(heart_is(0));
	CHECK(get_settings()->heart.has_on && !s_got.settings.heart.on);
	phone_leave();
}

/*
 * The fields of a message, each of which a phone of version 1 knows or skips by its type alone:
 * those it does not know, as a set, and where the one numbered inner is
 */
static uint32_t unknown_fields(pb_istream_t in, uint32_t known, uint32_t inner, pb_istream_t *out)
{
	uint32_t unknown = 0, tag;
	pb_wire_type_t type;
	bool eof;

	while (pb_decode_tag(&in, &type, &tag, &eof)) {
		pb_istream_t sub;

		if (tag > known)
			unknown |= 1u << tag;
		if (tag != inner) {
			if (!pb_skip_field(&in, type))
				break;
			continue;
		}
		CHECK(type == PB_WT_STRING);
		if (!pb_make_string_substream(&in, &sub))
			break;
		*out = sub;
		if (!pb_close_string_substream(&in, &sub))
			break;
	}
	CHECK(eof);
	return unknown;
}

/* A phone that knows version 1 of the activity service alone, against a watch with the sensor */
void test_heart_old_phone(void)
{
	const jcp_ReadHistoryRequest all = { 0 };
	jcp_SubscribeRequest subscribe = jcp_SubscribeRequest_init_zero;
	jcp_SubscribeResponse subscribed;
	jcp_Settings s = jcp_Settings_init_zero, back;
	jcp_HelloRequest request = phone_hello_request();
	const struct dc_settings_heart_set on = { .mask = 1u << DC_HEART_ON, .v.on = 1 };
	const struct phone_message *m;
	jcp_HelloResponse hello;
	bool activity = false;
	pb_istream_t in, tree = PB_ISTREAM_EMPTY;

	phone_connect();
	CHECK_EQ(phone_say_hello(&request, &hello), OK);
	for (size_t i = 0; i < hello.services_count; i++)
		activity |= hello.services[i].id == ACTIVITY && hello.services[i].version >= 1;
	CHECK(activity);

	/* What it asks for has nothing in it that it does not know */
	m = phone_answer(phone_ask(ACTIVITY, 1, NULL, NULL), 2000);
	CHECK(m != NULL && m->status == OK);
	in = pb_istream_from_buffer(m->payload, m->len);
	CHECK_EQ(unknown_fields(in, 6, 0, NULL), 0);
	m = phone_answer(phone_ask(ACTIVITY, 2, jcp_ReadHistoryRequest_fields, &all), 2000);
	CHECK(m != NULL && m->status == OK);
	in = pb_istream_from_buffer(m->payload, m->len);
	CHECK_EQ(unknown_fields(in, 6, 0, NULL), 0);
	/* Or, in the settings, one more value, which it can pass over */
	m = phone_answer(phone_ask(SETTINGS, 1, NULL, NULL), 2000);
	CHECK(m != NULL && m->status == OK);
	in = pb_istream_from_buffer(m->payload, m->len);
	CHECK_EQ(unknown_fields(in, 2, 1, &tree), 0);
	CHECK_EQ(unknown_fields(tree, 8, 0, NULL), 1u << 9);

	/* What it sets leaves the heart rate's as it is, off from the group before */
	s.has_haptics = true;
	s.haptics.has_on = true;
	s.haptics.on = true;
	CHECK_EQ(phone_call(SETTINGS, 2, jcp_Settings_fields, &s, jcp_Settings_fields, &back), OK);
	CHECK(back.haptics.on && heart_is(0));

	/* Of a change on the watch it hears with the event it has always had */
	subscribe.subscriptions_count = 1;
	subscribe.subscriptions[0].service = SETTINGS;
	CHECK_EQ(phone_call(0, 2, jcp_SubscribeRequest_fields, &subscribe,
			    jcp_SubscribeResponse_fields, &subscribed),
		 OK);
	CHECK(phone_event(SETTINGS, 1000) != NULL);
	CHECK_EQ(test_command(&dc_settings_heart_set, &on, sizeof(on)), DC_OK);
	m = phone_event(SETTINGS, 2000);
	CHECK(m != NULL && m->method == 0x8001);
	if (m != NULL) {
		in = pb_istream_from_buffer(m->payload, m->len);
		CHECK_EQ(unknown_fields(in, 8, 0, NULL), 1u << 9);
	}
	phone_leave();
}

#ifdef CONFIG_JANUS_HEART
/* The page on the watch is open for so long, on a wrist with that pulse, sure or not */
static void measure(uint16_t rate, bool skin, uint32_t ms)
{
	const struct sim_pulse arm = { .rate = rate, .strength = 20, .noise = 20, .skin = skin };
	const struct dc_system_screen lit = { .state = DC_SCREEN_ON };
	struct dc_health_hr_live live = { .on = 1 };

	sim_pulse_set(&arm);
	CHECK_EQ(dc_publish(&dc_system_screen, &lit, sizeof(lit)), DC_OK);
	CHECK_EQ(test_command(&dc_health_hr_live, &live, sizeof(live)), DC_OK);
	osal_sleep_ms(ms);
	live.on = 0;
	CHECK_EQ(test_command(&dc_health_hr_live, &live, sizeof(live)), DC_OK);
	osal_sleep_ms(50);
}

void test_heart_measured(void)
{
	const struct dc_time_set now = { .epoch = BEGIN + 30 };
	jcp_ReadHeartHistoryResponse r;
	jcp_HeartBucket b[4];
	jcp_Today today;
	jcp_Settings s;
	size_t count;

	phone_hello();
	/* The sensor is there, and with it the switch, before anything was measured */
	CHECK(get_settings()->has_heart && s_got.settings.heart.on);
	CHECK_EQ(read_heart(0, 0, 1, &r, b, 4, &count), NOT_READY);
	CHECK_EQ(test_command(&dc_time_set, &now, sizeof(now)), DC_OK);
	CHECK_EQ(read_heart(0, 0, 1, &r, b, 4, &count), OK);
	CHECK(count == 0 && !r.more && r.resting_count == 0);
	/* On a table there is nothing to tell, and no zero either */
	measure(72, false, 20000);
	CHECK_EQ(phone_call(ACTIVITY, 1, NULL, NULL, jcp_Today_fields, &today), OK);
	CHECK(!today.has_heart);
	measure(72, true, 20000);
	CHECK_EQ(phone_call(ACTIVITY, 1, NULL, NULL, jcp_Today_fields, &today), OK);
	CHECK(today.has_heart && abs((int)today.heart.bpm - 72) <= 3);
	CHECK(today.heart.measured_at > BEGIN + 50 && today.heart.measured_at < BEGIN + 75);
	CHECK_EQ(read_heart(0, 0, 1, &r, b, 4, &count), OK);
	CHECK(count == 1 && !r.more && r.resting_count == 0);
	CHECK(b[0].start == BEGIN && b[0].count == 1 && abs((int)b[0].mean - 72) <= 3);
	CHECK(b[0].low == b[0].mean && b[0].high == b[0].mean);
	/* Off for good by the phone: nothing in an hour. What there is stays */
	CHECK_EQ(set_heart(false, &s), OK);
	osal_sleep_ms(3600000);
	CHECK_EQ(read_heart(0, 0, 1, &r, b, 4, &count), OK);
	CHECK(count == 1 && r.covered_until > BEGIN + 3600);
	/* And on again: with the next minute, as it was due long ago */
	CHECK_EQ(set_heart(true, &s), OK);
	osal_sleep_ms(120000);
	CHECK_EQ(read_heart(r.next, 0, 1, &r, b, 4, &count), OK);
	CHECK(count == 1 && b[0].count == 1);
	phone_leave();
}
#endif /* CONFIG_JANUS_HEART */
