// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * What a phone can do with the watch, through every layer down to the services: its battery, its
 * clock, its history, its settings; the two that look for each other; and being forgotten.
 */
#include "harness.h"
#include "phone.h"

#include "datacenter/topics/health.h"
#include "datacenter/topics/phone.h"
#include "datacenter/topics/power.h"
#include "datacenter/topics/settings.h"
#include "datacenter/topics/time.h"
#include "janus/drivers/emul_eta4662.h"
#include "janus/drivers/sim_health.h"
#include "resources/path.h"
#include "sim_vbat.h"

#include <zephyr/drivers/adc/adc_emul.h>
#include <zephyr/fs/fs.h>

#include <pb_encode.h>

#include <errno.h>
#include <string.h>

enum {
	OK,
	UNKNOWN,
	INVALID,
	NOT_READY,
	BUSY,
	NO_ROOM,
	DENIED,
	FAILED
};
#define FORGOTTEN 7

#define POLL_MS (CONFIG_JANUS_HEALTH_POLL_S * 1000)
/* 2027-01-05 10:00 UTC, which London shows as 10:00 too */
#define T_10H 1799143200u
/* 2027-07-05 10:00 UTC, 11:00 there */
#define T_JULY 1814781600u

/* ---------------------------------------------------------------- time */

static struct dc_time_clock clock_now(void)
{
	struct dc_time_clock c = { 0 };

	CHECK_EQ(dc_read(&dc_time_clock, &c, sizeof(c)), DC_OK);
	return c;
}

/* What the watch shows, in ms since 1970, as anybody would work it out from time/clock */
static int64_t shown_ms(void)
{
	struct dc_time_clock c = clock_now();

	return (int64_t)(c.epoch - c.epoch % 60) * 1000 +
	       (uint32_t)(osal_time_ms() - c.minute_uptime_ms);
}

static const char *zone_now(void)
{
	static struct dc_settings_time t;

	CHECK_EQ(dc_read(&dc_settings_time, &t, sizeof(t)), DC_OK);
	return t.zone;
}

/* The phone's own clock */
static int64_t s_phone_ms;

static int64_t phone_ms(void)
{
	return s_phone_ms + osal_time_ms();
}

static int set_time(int64_t unix_ms, const char *zone, int offset, jcp_SetTimeResponse *response)
{
	jcp_SetTimeRequest t = { .utc_offset_min = offset };

	s_phone_ms = unix_ms - osal_time_ms();
	t.unix_ms = (uint64_t)unix_ms;
	snprintf(t.zone, sizeof(t.zone), "%s", zone);
	return phone_call(2, 1, jcp_SetTimeRequest_fields, &t, jcp_SetTimeResponse_fields,
			  response);
}

/* The watch shows the phone's time, to the hundredth of a second */
static void check_clock(void)
{
	int64_t off = shown_ms() - phone_ms();

	CHECK(off >= -10 && off <= 10);
}

void test_time(void)
{
	jcp_SetTimeResponse r;
	jcp_Time t;
	int64_t before;

	phone_hello();
	/* At any part of a second, forward and back, and the correction is what was made */
	for (int i = 0; i < 6; i++) {
		static const int64_t to[] = {
			T_10H * 1000ll + 1,	T_10H * 1000ll + 999,	T_10H * 1000ll + 7500,
			T_10H * 1000ll - 90250, T_10H * 1000ll + 59990, T_10H * 1000ll + 60000,
		};
		int64_t off;

		before = shown_ms();
		s_phone_ms = to[i] - osal_time_ms();
		off = phone_ms() - before;
		CHECK_EQ(set_time(to[i], "Europe/London", 0, &r), OK);
		CHECK(r.zone_known);
		if (r.correction_ms - off < -10 || r.correction_ms - off > 10) {
			printf("  %d: moved by %d ms, corrected by %d ms\n", i, (int)off,
			       (int)r.correction_ms);
			CHECK(false);
		}
		check_clock();
		/* Right already: nothing to speak of */
		CHECK_EQ(set_time(phone_ms(), "Europe/London", 0, &r), OK);
		CHECK(r.correction_ms >= -10 && r.correction_ms <= 10);
		check_clock();
	}
	CHECK_STR(zone_now(), "Europe/London");
	CHECK_EQ(phone_call(2, 2, NULL, NULL, jcp_Time_fields, &t), OK);
	CHECK_STR(t.zone, "Europe/London");
	CHECK_EQ(t.utc_offset_min, 0);
	CHECK((int64_t)t.unix_ms - phone_ms() >= -10 && (int64_t)t.unix_ms - phone_ms() <= 10);

	/* A zone the watch has no rules for: the offset, west and east */
	CHECK_EQ(set_time(T_10H * 1000ll, "Asia/Kathmandu", 345, &r), OK);
	CHECK(!r.zone_known);
	CHECK_STR(zone_now(), "UTC+05:45");
	CHECK_EQ(clock_now().utc_offset_min, 345);
	CHECK_EQ(clock_now().hour, 15);
	CHECK_EQ(clock_now().minute, 45);
	CHECK_EQ(phone_call(2, 2, NULL, NULL, jcp_Time_fields, &t), OK);
	CHECK_STR(t.zone, "");
	CHECK_EQ(t.utc_offset_min, 345);
	CHECK_EQ(set_time(T_10H * 1000ll, "America/St_Johns", -210, &r), OK);
	CHECK_STR(zone_now(), "UTC-03:30");
	CHECK_EQ(clock_now().hour, 6);
	CHECK_EQ(set_time(T_10H * 1000ll, "", 840, &r), OK);
	CHECK(!r.zone_known);
	CHECK_STR(zone_now(), "UTC+14:00");
	/* A phone that says such a name itself has told no zone */
	CHECK_EQ(set_time(T_10H * 1000ll, "UTC+02:00", 120, &r), OK);
	CHECK(!r.zone_known);

	/* One whose rules say something else than the phone: what the phone's user sees counts */
	CHECK_EQ(set_time(T_JULY * 1000ll, "Europe/London", 60, &r), OK);
	CHECK(r.zone_known);
	CHECK_EQ(clock_now().hour, 11);
	CHECK_EQ(set_time(T_JULY * 1000ll, "Europe/London", 0, &r), OK);
	CHECK(!r.zone_known);
	CHECK_STR(zone_now(), "UTC+00:00");
	CHECK_EQ(clock_now().hour, 10);
	phone_leave();
}

void test_time_refused(void)
{
	static const jcp_SetTimeRequest bad[] = {
		{ .unix_ms = 0 },
		{ .unix_ms = 946684800000ull - 1 },
		{ .unix_ms = 4102444800000ull },
		{ .unix_ms = UINT64_MAX },
		{ .unix_ms = T_10H * 1000ull, .utc_offset_min = 841 },
		{ .unix_ms = T_10H * 1000ull, .utc_offset_min = -841 },
		{ .unix_ms = T_10H * 1000ull, .utc_offset_min = INT32_MIN },
	};
	jcp_SetTimeRequest t = { .unix_ms = T_10H * 1000ull + 200, .zone = "Europe/London" };
	const struct phone_message *m;
	jcp_SetTimeResponse r;
	uint16_t first, second;

	phone_hello();
	CHECK_EQ(set_time(T_10H * 1000ll, "Asia/Shanghai", 480, &r), OK);
	for (size_t i = 0; i < DC_ARRAY_SIZE(bad); i++)
		CHECK_EQ(phone_call(2, 1, jcp_SetTimeRequest_fields, &bad[i], NULL, NULL), INVALID);
	check_clock();
	CHECK_STR(zone_now(), "UTC+08:00");

	/* One at a time */
	first = phone_ask(2, 1, jcp_SetTimeRequest_fields, &t);
	second = phone_ask(2, 1, jcp_SetTimeRequest_fields, &t);
	m = phone_answer(second, 100);
	CHECK(m != NULL && m->status == BUSY);
	m = phone_answer(first, 2000);
	CHECK(m != NULL && m->status == OK);

	/* Gone before the second was full: the clock stays, and the next phone may set it */
	CHECK_EQ(set_time(T_10H * 1000ll, "Europe/London", 0, &r), OK);
	t.unix_ms = T_JULY * 1000ull + 100;
	(void)phone_ask(2, 1, jcp_SetTimeRequest_fields, &t);
	phone_leave();
	osal_sleep_ms(1500);
	check_clock();
	phone_hello();
	CHECK_EQ(set_time(T_10H * 1000ll, "Europe/London", 0, &r), OK);
	phone_leave();
}

/* ---------------------------------------------------------------- who sets the clock */

static bool automatic_now(void)
{
	struct dc_settings_time t = { 0 };

	CHECK_EQ(dc_read(&dc_settings_time, &t, sizeof(t)), DC_OK);
	return t.automatic != 0;
}

/* The switch on the watch */
static void set_automatic(bool on)
{
	const struct dc_settings_time_set a = {
		.mask = 1u << DC_TIME_AUTOMATIC,
		.v.automatic = on,
	};

	CHECK_EQ(test_command(&dc_settings_time_set, &a, sizeof(a)), DC_OK);
}

static struct dc_settings_locale locale_now(void)
{
	struct dc_settings_locale l = { 0 };

	CHECK_EQ(dc_read(&dc_settings_locale, &l, sizeof(l)), DC_OK);
	return l;
}

/* The language and whose it is: the phone's or the user's */
static bool locale_is(const char *language, bool automatic)
{
	struct dc_settings_locale l = locale_now();
	bool so = strcmp(l.language, language) == 0 && l.automatic == automatic;

	if (!so)
		printf("  the language is %s, automatic %u\n", l.language, l.automatic);
	return so;
}

/* What the watch's user does on the watch: with a phone automatic goes off with the language */
static void choose_language(const char *language, bool phone_is_known)
{
	struct dc_settings_locale_set a = { .mask = 1u << DC_LOCALE_LANGUAGE };

	if (phone_is_known)
		a.mask |= 1u << DC_LOCALE_AUTOMATIC;
	snprintf(a.v.language, sizeof(a.v.language), "%s", language);
	CHECK_EQ(test_command(&dc_settings_locale_set, &a, sizeof(a)), DC_OK);
}

static uint8_t link_state(void)
{
	struct dc_phone_link l = { .state = 77 };

	CHECK_EQ(dc_read(&dc_phone_link, &l, sizeof(l)), DC_OK);
	return l.state;
}

/*
 * As the watch starts: until the link has read its bonds nobody knows whether there is a phone, and
 * a switch that is off stays off, or it would be on after each restart. If there is none it goes
 * on, and it cannot be off then. There was no phone either whose language could go: the one that
 * the user has chosen without a phone is there after each restart
 */
void test_automatic_start(void)
{
	CHECK_EQ(link_state(), DC_PHONE_UNAVAILABLE);
	CHECK(automatic_now());
	CHECK(locale_is("en", true));
	set_automatic(false);
	choose_language("zh", false);
	osal_sleep_ms(100);
	CHECK(!automatic_now());

	/* No phone */
	link_set_known(false);
	osal_sleep_ms(100);
	CHECK_EQ(link_state(), DC_PHONE_NONE);
	CHECK(automatic_now());
	CHECK(locale_is("zh", true));
	set_automatic(false);
	osal_sleep_ms(100);
	CHECK(automatic_now());
	choose_language("en", false);
	osal_sleep_ms(100);
	CHECK(locale_is("en", true));
}

/* The switch keeps while its phone is known, there or away, and goes on with the phone's end */
void test_automatic_forgotten(void)
{
	link_set_known(true);
	CHECK_EQ(link_state(), DC_PHONE_AWAY);
	set_automatic(false);
	phone_hello();
	CHECK_EQ(link_state(), DC_PHONE_CONNECTED);
	phone_leave();
	osal_sleep_ms(100);
	CHECK_EQ(link_state(), DC_PHONE_AWAY);
	CHECK(!automatic_now());
	link_set_known(false);
	osal_sleep_ms(100);
	CHECK_EQ(link_state(), DC_PHONE_NONE);
	CHECK(automatic_now());

	/* The next one begins with it on, and one that goes by itself leaves it on */
	link_set_known(true);
	CHECK(automatic_now());
	set_automatic(false);
	phone_hello();
	CHECK_EQ(phone_call(0, 4, NULL, NULL, NULL, NULL), OK);
	CHECK_EQ(phone_ended(1000), FORGOTTEN);
	osal_sleep_ms(100);
	CHECK_EQ(link_state(), DC_PHONE_NONE);
	CHECK(automatic_now());
}

/* While the watch's user sets the clock, no phone does: neither clock nor zone */
void test_time_denied(void)
{
	jcp_SetTimeRequest odd = { .unix_ms = 0 };
	jcp_SetTimeResponse r;
	int64_t off;

	link_set_known(true);
	phone_hello();
	CHECK_EQ(set_time(T_10H * 1000ll, "Europe/London", 0, &r), OK);
	set_automatic(false);
	off = shown_ms() - osal_time_ms();
	CHECK_EQ(set_time(T_JULY * 1000ll, "Asia/Kathmandu", 345, &r), DENIED);
	osal_sleep_ms(1500);
	CHECK(shown_ms() - osal_time_ms() - off >= -10 && shown_ms() - osal_time_ms() - off <= 10);
	CHECK_STR(zone_now(), "Europe/London");
	/* What no watch takes is no matter of who sets the clock */
	CHECK_EQ(phone_call(2, 1, jcp_SetTimeRequest_fields, &odd, NULL, NULL), INVALID);
	/* It may still ask */
	{
		jcp_Time t;

		CHECK_EQ(phone_call(2, 2, NULL, NULL, jcp_Time_fields, &t), OK);
	}
	set_automatic(true);
	CHECK_EQ(set_time(T_JULY * 1000ll, "Asia/Kathmandu", 345, &r), OK);
	check_clock();
	CHECK_STR(zone_now(), "UTC+05:45");
	CHECK_EQ(set_time(T_10H * 1000ll, "Europe/London", 0, &r), OK);
	phone_leave();
	link_set_known(false);
}

/*
 * The switch goes off while the watch waits for the phone's next second: nothing has happened to
 * the clock, and the zone, which goes first, is what it was
 */
void test_time_denied_late(void)
{
	static const struct {
		const char *zone;
		int offset;
	} to[] = { { "Europe/London", 0 }, { "Asia/Kathmandu", 345 } };
	const struct phone_message *m;
	jcp_SetTimeResponse r;

	link_set_known(true);
	phone_hello();
	CHECK_EQ(set_time(T_10H * 1000ll, "Europe/London", 0, &r), OK);
	for (size_t i = 0; i < DC_ARRAY_SIZE(to); i++) {
		jcp_SetTimeRequest t = { .unix_ms = T_JULY * 1000ull + 200,
					 .utc_offset_min = to[i].offset };
		int64_t off = shown_ms() - osal_time_ms();
		uint16_t id;

		snprintf(t.zone, sizeof(t.zone), "%s", to[i].zone);
		id = phone_ask(2, 1, jcp_SetTimeRequest_fields, &t);
		CHECK(phone_answer(id, 300) == NULL);
		set_automatic(false);
		m = phone_answer(id, 2000);
		CHECK(m != NULL && m->status == DENIED);
		osal_sleep_ms(1500);
		/* The clock is read again with a zone, and the RTC here ticks whole seconds when it
		 * likes: one off either way, and nowhere near July */
		off = shown_ms() - osal_time_ms() - off;
		CHECK(off >= -1010 && off <= 1010);
		CHECK_STR(zone_now(), "Europe/London");
		CHECK(!automatic_now());
		set_automatic(true);
	}
	/* Nothing is left of it */
	CHECK_EQ(set_time(T_10H * 1000ll, "Europe/London", 0, &r), OK);
	check_clock();
	phone_leave();
	link_set_known(false);
}

/* ---------------------------------------------------------------- device */

static void set_battery(uint8_t percent, bool on, enum emul_eta4662_charge state)
{
	(void)adc_emul_const_raw_value_set(SIM_VBAT_ADC, SIM_VBAT_CHANNEL,
					   (int)sim_vbat_mv(percent, on));
	emul_eta4662_input(SIM_CHARGER, on, state);
}

void test_battery(void)
{
	struct dc_power_battery b;
	jcp_Battery got;

	phone_hello();
	CHECK_EQ(phone_call(1, 1, NULL, NULL, jcp_Battery_fields, &got), OK);
	CHECK_EQ(dc_read(&dc_power_battery, &b, sizeof(b)), DC_OK);
	CHECK_EQ(got.percent, b.percent);
	CHECK(got.percent > 0);
	CHECK_EQ(got.state, jcp_CHARGE_STATE_NOT_CHARGING);
	CHECK(got.has_external_power && !got.external_power);
	set_battery(80, true, EMUL_ETA4662_CHARGING);
	osal_sleep_ms(1000);
	CHECK_EQ(phone_call(1, 1, NULL, NULL, jcp_Battery_fields, &got), OK);
	CHECK_EQ(got.state, jcp_CHARGE_STATE_CHARGING);
	CHECK(got.external_power);
	set_battery(80, true, EMUL_ETA4662_DONE);
	osal_sleep_ms(1000);
	CHECK_EQ(phone_call(1, 1, NULL, NULL, jcp_Battery_fields, &got), OK);
	CHECK_EQ(got.state, jcp_CHARGE_STATE_FULL);
	CHECK(got.external_power);
	set_battery(80, false, EMUL_ETA4662_CHARGING);
	osal_sleep_ms(1000);
	phone_leave();
}

static struct dc_phone_locate locate_now(void)
{
	struct dc_phone_locate l = { 0 };

	CHECK_EQ(dc_read(&dc_phone_locate, &l, sizeof(l)), DC_OK);
	return l;
}

static int locate(uint32_t seconds)
{
	const jcp_LocateRequest r = { .duration_s = seconds };

	return phone_call(1, 2, jcp_LocateRequest_fields, &r, NULL, NULL);
}

void test_locate(void)
{
	uint32_t start;

	phone_hello();
	CHECK_EQ(locate_now().on, 0);
	CHECK_EQ(locate(31), INVALID);
	CHECK_EQ(locate(UINT32_MAX), INVALID);
	CHECK_EQ(locate_now().on, 0);

	/* For as long as asked */
	start = osal_time_ms();
	CHECK_EQ(locate(5), OK);
	CHECK_EQ(locate_now().on, 1);
	CHECK(locate_now().until_ms - start >= 5000 && locate_now().until_ms - start < 5010);
	phone_listen(4900);
	CHECK_EQ(locate_now().on, 1);
	phone_listen(200);
	CHECK_EQ(locate_now().on, 0);

	/*
	 * Until the phone stops it, or the user of the watch; again from the start if asked again
	 */
	CHECK_EQ(locate(30), OK);
	phone_listen(1500);
	CHECK_EQ(locate(0), OK);
	CHECK_EQ(locate_now().on, 0);
	CHECK_EQ(locate(3), OK);
	phone_listen(2000);
	CHECK_EQ(locate(3), OK);
	phone_listen(2000);
	CHECK_EQ(locate_now().on, 1);
	CHECK_EQ(test_command(&dc_phone_locate_stop, NULL, 0), DC_OK);
	CHECK_EQ(locate_now().on, 0);
	CHECK_EQ(test_command(&dc_phone_locate_stop, NULL, 0), DC_OK);

	/* The phone may be gone for that to be over: somebody may still look for the watch */
	CHECK_EQ(locate(3), OK);
	phone_leave();
	CHECK_EQ(locate_now().on, 1);
	osal_sleep_ms(3100);
	CHECK_EQ(locate_now().on, 0);
}

/* ---------------------------------------------------------------- activity */

static uint32_t s_steps = 20000;

static void walk(uint32_t steps)
{
	s_steps += steps;
	sim_health_set(72, s_steps, true);
	osal_sleep_ms(POLL_MS + 10);
}

static void set_clock(uint32_t epoch)
{
	const struct dc_time_set a = { .epoch = epoch };

	CHECK_EQ(test_command(&dc_time_set, &a, sizeof(a)), DC_OK);
}

static int read_history(uint32_t from, uint32_t limit, unsigned int channel,
			jcp_ReadHistoryResponse *r, jcp_Bucket *out, size_t max, size_t *count)
{
	static uint16_t id = 40000;
	const jcp_ReadHistoryRequest request = { .from = from, .limit = limit };
	const struct vector_header h = { REQUEST, 0, 3, 2, ++id };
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
	/* As long as it may be on this channel, and no longer */
	CHECK(m->len + 8 <= (channel == 0 ? 1024u : CONFIG_JANUS_COMPANION_MESSAGE_MAX));
	CHECK(m->len + 8 <= phone.max_message);
	if (m->status == OK)
		CHECK(phone_decode_history(m->payload, m->len, r, out, max, count));
	return m->status;
}

/* Before anybody has set the clock, there is no history to give. The first group that sets it */
void test_history_none(void)
{
	jcp_ReadHistoryResponse r;
	jcp_Today today;
	jcp_Bucket b[4];
	jcp_SetTimeResponse set;
	size_t count;

	phone_hello();
	CHECK_EQ(read_history(0, 0, 1, &r, b, 4, &count), NOT_READY);
	/* The day is there, whatever it is */
	CHECK_EQ(phone_call(3, 1, NULL, NULL, jcp_Today_fields, &today), OK);
	CHECK(today.day > 20000000);
	CHECK_EQ(set_time(T_10H * 1000ll, "Europe/London", 0, &set), OK);
	CHECK_EQ(read_history(0, 0, 1, &r, b, 4, &count), OK);
	CHECK(r.history_id != 0);
	CHECK_EQ(r.bucket_s, 900);
	phone_leave();
}

void test_today(void)
{
	struct dc_settings_health goal;
	jcp_Today t;
	uint32_t steps;

	phone_hello();
	set_clock(T_10H);
	sim_health_set(71, s_steps, true);
	osal_sleep_ms(POLL_MS + 10);
	walk(10);
	CHECK_EQ(phone_call(3, 1, NULL, NULL, jcp_Today_fields, &t), OK);
	CHECK_EQ(t.day, 20270105);
	CHECK(t.has_steps && t.has_step_goal);
	CHECK_EQ(dc_read(&dc_settings_health, &goal, sizeof(goal)), DC_OK);
	CHECK_EQ(t.step_goal, goal.step_goal);
	/* Nothing here measures these */
	CHECK(!t.has_distance_m && !t.has_active_kcal);
	CHECK(t.has_heart);
	CHECK_EQ(t.heart.bpm, 72);
	CHECK(t.heart.measured_at > 0);
	steps = t.steps;
	walk(321);
	CHECK_EQ(phone_call(3, 1, NULL, NULL, jcp_Today_fields, &t), OK);
	CHECK_EQ(t.steps, steps + 321);
	/* By the local day, not by UTC's */
	set_clock(T_10H + 14 * 3600);
	CHECK_EQ(phone_call(3, 1, NULL, NULL, jcp_Today_fields, &t), OK);
	CHECK_EQ(t.day, 20270106);
	CHECK_EQ(t.steps, 0);
	phone_leave();
}

#define BUCKETS 200

/* The phone's copy of the history, kept as the specification says (activity) */
static struct {
	jcp_Bucket b[BUCKETS + 20];
	size_t count;
	uint32_t next, id;
	uint32_t pages;
} s_copy;

static void copy_put(const jcp_Bucket *b)
{
	size_t i = s_copy.count;

	while (i > 0 && s_copy.b[i - 1].start > b->start)
		i--;
	if (i > 0 && s_copy.b[i - 1].start == b->start) {
		s_copy.b[i - 1] = *b;
		return;
	}
	memmove(&s_copy.b[i + 1], &s_copy.b[i], (s_copy.count - i) * sizeof(*b));
	s_copy.b[i] = *b;
	s_copy.count++;
}

/* Read what is new, page by page */
static void sync_history(uint32_t limit, unsigned int channel)
{
	static jcp_Bucket page[BUCKETS + 20];
	jcp_ReadHistoryResponse r;
	int before = test_failures;
	size_t count;

	s_copy.pages = 0;
	do {
		uint32_t from = s_copy.next;

		CHECK_EQ(read_history(from, limit, channel, &r, page, DC_ARRAY_SIZE(page), &count),
			 OK);
		if (s_copy.pages++ > 0)
			CHECK_EQ(r.history_id, s_copy.id);
		s_copy.id = r.history_id;
		if (limit != 0)
			CHECK(count <= limit);
		for (size_t i = 0; i < count; i++) {
			CHECK(page[i].start >= from && page[i].start % 900 == 0);
			CHECK(page[i].steps > 0);
			if (i > 0)
				CHECK(page[i].start > page[i - 1].start);
			copy_put(&page[i]);
		}
		/*
		 * The watch's clock has gone back: what it has deleted goes here too, and on from
		 * there
		 */
		if (r.next < from) {
			CHECK(count == 0 && !r.more);
			while (s_copy.count > 0 && s_copy.b[s_copy.count - 1].start >= r.next)
				s_copy.count--;
			r.more = true;
			from = 0;
		}
		if (r.more)
			CHECK(r.next > from);
		s_copy.next = r.next;
	} while (r.more && s_copy.pages < 200 && test_failures == before);
}

/* The copy is what the watch has, bucket for bucket, from the first of the copy's times on */
static void check_copy(uint32_t from)
{
	static struct {
		struct dc_health_history head;
		struct dc_health_bucket b[BUCKETS + 20];
	} all;
	size_t i = 0;

	CHECK_EQ(dc_query(&dc_health_history, &from, sizeof(from), &all, sizeof(all), NULL), DC_OK);
	CHECK_EQ(all.head.more, 0);
	while (i < s_copy.count && s_copy.b[i].start < from)
		i++;
	CHECK_EQ(s_copy.count - i, all.head.count);
	for (size_t k = 0; k < all.head.count && i < s_copy.count; k++, i++) {
		CHECK_EQ(s_copy.b[i].start, all.b[k].start);
		CHECK_EQ(s_copy.b[i].steps, all.b[k].steps);
		CHECK_EQ(s_copy.b[i].utc_offset_min, all.b[k].utc_offset_min);
	}
}

void test_history(void)
{
	/* A day the other groups leave alone */
	const uint32_t begin = T_10H + 20 * 86400;
	jcp_ReadHistoryResponse r;
	jcp_SetTimeResponse set;
	jcp_Bucket b[4];
	size_t count;

	memset(&s_copy, 0, sizeof(s_copy));
	phone_hello();
	CHECK_EQ(set_time(begin * 1000ll, "Asia/Kathmandu", 345, &set), OK);
	/* Nothing counted yet, but the watch is sure of that */
	s_copy.next = begin;
	CHECK_EQ(read_history(begin, 0, 1, &r, b, 4, &count), OK);
	CHECK_EQ(count, 0);
	CHECK(r.covered_until >= begin && !r.more);
	CHECK_EQ(r.next, begin);

	/* The bucket that is counting: again each time, with what it has by now */
	walk(11);
	sync_history(0, 1);
	CHECK_EQ(s_copy.count, 1);
	CHECK_EQ(s_copy.b[0].steps, 11);
	CHECK_EQ(s_copy.next, begin);
	walk(5);
	sync_history(0, 1);
	CHECK_EQ(s_copy.count, 1);
	CHECK_EQ(s_copy.b[0].steps, 16);

	/* A day and a half of them, more than any message holds; not every one was walked in */
	for (uint32_t i = 1; i < BUCKETS; i++) {
		set_clock(begin + i * 900);
		if (i % 7 != 0)
			walk(1000 + i);
	}
	sync_history(0, 1);
	CHECK(s_copy.pages > 1);
	check_copy(begin);
	/* The same in every size of page, on either channel, and over what is there already */
	s_copy.next = begin;
	sync_history(7, 1);
	check_copy(begin);
	CHECK(s_copy.pages >= BUCKETS * 6 / 7 / 7);
	memset(&s_copy, 0, sizeof(s_copy));
	s_copy.next = begin;
	sync_history(0, 0);
	check_copy(begin);
	phone_leave();

	phone.max_message = 1024;
	phone_hello();
	memset(&s_copy, 0, sizeof(s_copy));
	s_copy.next = begin;
	sync_history(0, 1);
	check_copy(begin);
	sync_history(1, 1);
	CHECK_EQ(s_copy.pages, 1);

	/*
	 * The clock is set back by a day: what would be in the future is deleted, and the phone,
	 * whose next is in the future now, is told where to go on
	 */
	set_clock(begin + 40 * 900);
	CHECK_EQ(read_history(s_copy.next, 0, 1, &r, b, 4, &count), OK);
	CHECK_EQ(count, 0);
	CHECK_EQ(r.next, begin + 40 * 900);
	sync_history(0, 1);
	CHECK_EQ(s_copy.pages, 2);
	check_copy(begin);
	walk(3);
	set_clock(begin + 41 * 900);
	walk(4);
	sync_history(0, 1);
	check_copy(begin);
	phone_leave();
}

/* ---------------------------------------------------------------- settings */

static int set_settings(const jcp_Settings *s, jcp_Settings *response)
{
	return phone_call(4, 2, jcp_Settings_fields, s, jcp_Settings_fields, response);
}

static jcp_GetSettingsResponse s_got;

static const jcp_Settings *get_settings(void)
{
	CHECK_EQ(phone_call(4, 1, NULL, NULL, jcp_GetSettingsResponse_fields, &s_got), OK);
	return &s_got.settings;
}

static bool same_settings(const jcp_Settings *a, const jcp_Settings *b)
{
	uint8_t x[256], y[256];
	pb_ostream_t s = pb_ostream_from_buffer(x, sizeof(x));
	pb_ostream_t t = pb_ostream_from_buffer(y, sizeof(y));

	return pb_encode(&s, jcp_Settings_fields, a) && pb_encode(&t, jcp_Settings_fields, b) &&
	       s.bytes_written == t.bytes_written && memcmp(x, y, s.bytes_written) == 0;
}

static void write_file(const char *path, const char *text)
{
	struct fs_file_t f;

	fs_file_t_init(&f);
	CHECK_EQ(fs_open(&f, path, FS_O_CREATE | FS_O_WRITE | FS_O_TRUNC), 0);
	CHECK_EQ(fs_write(&f, text, strlen(text)), (ssize_t)strlen(text));
	CHECK_EQ(fs_close(&f), 0);
	resource_changed();
}

/* A build that does not read the resources of /user: a list there is no list of the watch's */
void test_settings_languages_passed_over(void)
{
	struct fs_dirent st;

	phone_hello();
	CHECK_EQ(fs_mkdir("/user/lang"), 0);
	write_file("/user/lang/index.txt", "en\tEnglish\n");
	(void)get_settings();
	CHECK_EQ(s_got.languages_count, 0);
	CHECK_EQ(fs_stat("/user/lang/index.txt", &st), 0);
	phone_leave();
}

void test_settings_languages(void)
{
	static const char list[] = "# fields: code name\n"
				   "en\tEnglish\n"
				   "zh\t\xe7\xae\x80\xe4\xbd\x93\xe4\xb8\xad\xe6\x96\x87\n"
				   "no-name\t\n"
				   "\tno code\n"
				   "nothing\n"
				   "\n"
				   "toolong1\tA code of eight\n"
				   "xx\tA name that is longer than any the watch can keep\n"
				   "seven77\tA name of just thirty-one bytes\n"
				   "de\tDeutsch";
	char many[600] = "";
	jcp_Settings change = jcp_Settings_init_zero;

	phone_hello();
	/* No list: none, and none can be chosen */
	(void)get_settings();
	CHECK_EQ(s_got.languages_count, 0);
	(void)fs_mkdir("/user/lang");
	write_file("/user/lang/index.txt", list);
	(void)get_settings();
	CHECK_EQ(s_got.languages_count, 4);
	CHECK_STR(s_got.languages[0].code, "en");
	CHECK_STR(s_got.languages[0].name, "English");
	CHECK_STR(s_got.languages[1].name, "\xe7\xae\x80\xe4\xbd\x93\xe4\xb8\xad\xe6\x96\x87");
	CHECK_STR(s_got.languages[2].code, "seven77");
	CHECK_STR(s_got.languages[2].name, "A name of just thirty-one bytes");
	CHECK_STR(s_got.languages[3].code, "de");
	CHECK_STR(s_got.languages[3].name, "Deutsch");

	change.has_locale = true;
	change.locale.has_language = true;
	strcpy(change.locale.language, "fr");
	CHECK_EQ(set_settings(&change, &change), INVALID);
	strcpy(change.locale.language, "zh");
	CHECK_EQ(set_settings(&change, &change), OK);
	CHECK_STR(get_settings()->locale.language, "zh");

	/* Sixteen at most, however many there are */
	for (int i = 0; i < 20; i++)
		snprintf(many + strlen(many), sizeof(many) - strlen(many), "l%02d\tLanguage %d\n",
			 i, i);
	write_file("/user/lang/index.txt", many);
	(void)get_settings();
	CHECK_EQ(s_got.languages_count, 16);
	CHECK_STR(s_got.languages[15].name, "Language 15");
	write_file("/user/lang/index.txt", list);
	phone_leave();
}

#define KEEP 5000000u

static void set_quiet(jcp_QuietSettings *q, uint32_t from, uint32_t to)
{
	q->has_from_min = from != KEEP;
	q->from_min = from != KEEP ? from : 0;
	q->has_to_min = to != KEEP;
	q->to_min = to != KEEP ? to : 0;
}

static void set_sit(jcp_SitSettings *s, uint32_t from, uint32_t to)
{
	s->has_from_min = from != KEEP;
	s->from_min = from != KEEP ? from : 0;
	s->has_to_min = to != KEEP;
	s->to_min = to != KEEP ? to : 0;
}

/* A setting set, as the services have it, and one that the phone sees */
void test_settings(void)
{
	jcp_Settings all = jcp_Settings_init_zero, now, response;
	struct dc_settings_display display;
	struct dc_settings_locale locale;
	struct dc_settings_device device;
	struct dc_settings_health health;
	struct dc_settings_time time;
	struct dc_settings_quiet quiet;
	struct dc_settings_haptics haptics;
	struct dc_settings_sit sit;
	char zone[sizeof(time.zone)];

	snprintf(zone, sizeof(zone), "%s", zone_now());
	phone_hello();
	now = *get_settings();
	CHECK(now.display.has_brightness && now.display.has_raise_to_wake &&
	      now.display.has_timeout_s && now.locale.has_language && now.locale.has_hour12 &&
	      now.device.has_name && now.goals.has_steps && now.time.has_automatic &&
	      now.time.automatic && now.locale.has_automatic && now.locale.automatic);
	/* Do Not Disturb and the reminder to get up are off until somebody turns them on */
	CHECK(now.quiet.has_automatic && !now.quiet.automatic && now.quiet.from_min == 1320 &&
	      now.quiet.to_min == 420 && now.haptics.has_on && now.haptics.on);
	CHECK(now.sit.has_on && !now.sit.on && now.sit.interval_min == 60 &&
	      now.sit.from_min == 540 && now.sit.to_min == 1260);

	/* All at once */
	all.has_display = true;
	all.display.has_brightness = true;
	all.display.brightness = 33;
	all.display.has_raise_to_wake = true;
	all.display.raise_to_wake = !now.display.raise_to_wake;
	all.display.has_timeout_s = true;
	all.display.timeout_s = 25;
	all.has_locale = true;
	all.locale.has_language = true;
	strcpy(all.locale.language, "de");
	all.locale.has_hour12 = true;
	all.locale.hour12 = !now.locale.hour12;
	all.locale.has_automatic = true;
	all.locale.automatic = false;
	all.has_device = true;
	all.device.has_name = true;
	strcpy(all.device.name, "\xe6\x89\x8b\xe8\xa1\xa8 7");
	all.has_goals = true;
	all.goals.has_steps = true;
	all.goals.steps = 7777;
	all.has_time = true;
	all.time.has_automatic = true;
	all.time.automatic = false;
	all.has_quiet = true;
	set_quiet(&all.quiet, 0, 1439);
	all.quiet.has_automatic = true;
	all.quiet.automatic = true;
	all.has_haptics = true;
	all.haptics.has_on = true;
	all.has_sit = true;
	set_sit(&all.sit, 1439, 0);
	all.sit.has_on = true;
	all.sit.on = true;
	all.sit.has_interval_min = true;
	all.sit.interval_min = 240;
	CHECK_EQ(set_settings(&all, &response), OK);
	CHECK(same_settings(&response, &all));
	CHECK(same_settings(get_settings(), &all));
	CHECK_EQ(dc_read(&dc_settings_display, &display, sizeof(display)), DC_OK);
	CHECK_EQ(display.brightness, 33);
	CHECK_EQ(display.raise_to_wake, all.display.raise_to_wake);
	CHECK_EQ(display.timeout_s, 25);
	CHECK_EQ(dc_read(&dc_settings_locale, &locale, sizeof(locale)), DC_OK);
	CHECK_STR(locale.language, "de");
	CHECK_EQ(locale.hour12, all.locale.hour12);
	CHECK_EQ(locale.automatic, 0);
	CHECK_EQ(dc_read(&dc_settings_device, &device, sizeof(device)), DC_OK);
	CHECK_STR(device.name, "\xe6\x89\x8b\xe8\xa1\xa8 7");
	CHECK_EQ(dc_read(&dc_settings_health, &health, sizeof(health)), DC_OK);
	CHECK_EQ(health.step_goal, 7777);
	/* The switch, and not the zone with it */
	CHECK_EQ(dc_read(&dc_settings_time, &time, sizeof(time)), DC_OK);
	CHECK_EQ(time.automatic, 0);
	CHECK_STR(time.zone, zone);
	CHECK_EQ(dc_read(&dc_settings_quiet, &quiet, sizeof(quiet)), DC_OK);
	CHECK(quiet.automatic == 1 && quiet.from_min == 0 && quiet.to_min == 1439);
	CHECK_EQ(dc_read(&dc_settings_haptics, &haptics, sizeof(haptics)), DC_OK);
	CHECK_EQ(haptics.on, 0);
	CHECK_EQ(dc_read(&dc_settings_sit, &sit, sizeof(sit)), DC_OK);
	CHECK(sit.on == 1 && sit.interval_min == 240 && sit.from_min == 1439 && sit.to_min == 0);

	/* One moment of a period, the other one staying */
	response = (jcp_Settings)jcp_Settings_init_zero;
	response.has_quiet = true;
	response.quiet.has_to_min = true;
	response.quiet.to_min = 420;
	response.has_sit = true;
	response.sit.has_to_min = true;
	response.sit.to_min = 420;
	CHECK_EQ(set_settings(&response, &response), OK);
	all.quiet.to_min = 420;
	all.sit.to_min = 420;
	CHECK(same_settings(&response, &all));

	/* One alone, which is 0; none; and one of the watch's own that no phone can set */
	response = (jcp_Settings)jcp_Settings_init_zero;
	response.has_display = true;
	response.display.has_timeout_s = true;
	CHECK_EQ(set_settings(&response, &response), OK);
	all.display.timeout_s = 0;
	CHECK(same_settings(&response, &all));
	response = (jcp_Settings)jcp_Settings_init_zero;
	response.has_time = true;
	response.time.has_automatic = true;
	response.time.automatic = true;
	CHECK_EQ(set_settings(&response, &response), OK);
	all.time.automatic = true;
	CHECK(same_settings(&response, &all));
	response = (jcp_Settings)jcp_Settings_init_zero;
	response.has_locale = true;
	response.locale.has_automatic = true;
	response.locale.automatic = true;
	CHECK_EQ(set_settings(&response, &response), OK);
	all.locale.automatic = true;
	CHECK(same_settings(&response, &all));
	response = (jcp_Settings)jcp_Settings_init_zero;
	CHECK_EQ(set_settings(&response, &response), OK);
	CHECK(same_settings(&response, &all));
	{
		const struct dc_settings_display_set dark = { .mask = 1u << DC_DISPLAY_BRIGHTNESS };

		CHECK_EQ(test_command(&dc_settings_display_set, &dark, sizeof(dark)), DC_OK);
		CHECK_EQ(get_settings()->display.brightness, 1);
	}
	phone_leave();
}

/* All or nothing: each bad value beside good ones, in the commands before and after its own */
void test_settings_refused(void)
{
	static const char *const names[] = { "", "a\nb", "\x7f", "\xc2\x85" };
	jcp_Settings good = jcp_Settings_init_zero, bad, before;

	phone_hello();
	before = *get_settings();
	good.has_display = true;
	good.display.has_brightness = true;
	good.display.brightness = 77;
	good.has_locale = true;
	good.locale.has_hour12 = true;
	good.locale.hour12 = !before.locale.hour12;
	good.has_goals = true;
	good.goals.has_steps = true;
	good.goals.steps = 5000;

	for (int i = 0; i < 9; i++) {
		static const uint32_t brightness[] = { 0, 101, UINT32_MAX };
		static const uint32_t goals[] = { 0, 99, 100001 };

		bad = good;
		if (i < 3) {
			bad.display.brightness = brightness[i];
		} else if (i < 6) {
			bad.goals.steps = goals[i - 3];
		} else if (i < 7) {
			bad.display.has_timeout_s = true;
			bad.display.timeout_s = 3601;
		} else {
			bad.locale.has_language = true;
			strcpy(bad.locale.language, i == 7 ? "" : "tlh");
		}
		CHECK_EQ(set_settings(&bad, &bad), INVALID);
	}
	/* A period from a moment until the same one, also with one of the two as it was */
	for (int i = 0; i < 14; i++) {
		const bool quiet = i < 7;
		const uint32_t from = quiet ? before.quiet.from_min : before.sit.from_min;
		const uint32_t to = quiet ? before.quiet.to_min : before.sit.to_min;
		/* KEEP leaves the watch's own */
		const uint32_t periods[][2] = {
			{ 600, 600 },	      { 1440, 600 }, { 600, 1440 },  { 70000, KEEP },
			{ KEEP, UINT32_MAX }, { to, KEEP },  { KEEP, from },
		};

		bad = good;
		bad.has_quiet = quiet;
		bad.has_sit = !quiet;
		if (quiet)
			set_quiet(&bad.quiet, periods[i][0], periods[i][1]);
		else
			set_sit(&bad.sit, periods[i - 7][0], periods[i - 7][1]);
		CHECK_EQ(set_settings(&bad, &bad), INVALID);
	}
	for (uint32_t i = 0; i < 3; i++) {
		static const uint32_t intervals[] = { 0, 14, 241 };

		bad = good;
		bad.has_sit = true;
		bad.sit.has_interval_min = true;
		bad.sit.interval_min = intervals[i];
		CHECK_EQ(set_settings(&bad, &bad), INVALID);
	}
	for (size_t i = 0; i < DC_ARRAY_SIZE(names); i++) {
		bad = good;
		bad.has_device = true;
		bad.device.has_name = true;
		snprintf(bad.device.name, sizeof(bad.device.name), "%s", names[i]);
		CHECK_EQ(set_settings(&bad, &bad), INVALID);
	}
	CHECK(same_settings(get_settings(), &before));

	/* Texts no encoder of ours writes: too long, and no UTF-8 */
	{
		static const uint8_t longer[] = "\x1a\x22\x0a\x20"
						"12345678901234567890123456789012";
		static const uint8_t broken[] = { 0x1a, 0x04, 0x0a, 0x02, 0xc3, 0x28 };
		const struct phone_message *m;

		phone_send(0, &(struct vector_header){ REQUEST, 0, 4, 2, 601 }, longer,
			   sizeof(longer) - 1);
		m = phone_answer(601, 1000);
		CHECK(m != NULL && m->status == INVALID);
		phone_send(0, &(struct vector_header){ REQUEST, 0, 4, 2, 602 }, broken,
			   sizeof(broken));
		m = phone_answer(602, 1000);
		CHECK(m != NULL && m->status == INVALID);
	}
	CHECK(same_settings(get_settings(), &before));
	phone_leave();
}

/* ---------------------------------------------------------------- whose the language is */

static void count_locale(const struct dc_topic_info *info, void *user)
{
	if (info->t == &dc_settings_locale)
		*(uint32_t *)user = info->count;
}

/* How often anybody has heard of a language: twice for one change, and the first was half of it */
static uint32_t locale_count(void)
{
	uint32_t count = 0;

	dc_foreach(count_locale, &count);
	return count;
}

/* A Set of a language alone, which is the phone's own */
static jcp_Settings phone_language(const char *language)
{
	jcp_Settings s = jcp_Settings_init_zero;

	s.has_locale = true;
	s.locale.has_language = true;
	snprintf(s.locale.language, sizeof(s.locale.language), "%s", language);
	return s;
}

/* The phone's language counts until the user chooses one, on the watch or on the phone */
void test_language_denied(void)
{
	jcp_Settings change, before, response;
	uint32_t count;

	link_set_known(true);
	phone_hello();
	change = phone_language("zh");
	CHECK_EQ(set_settings(&change, &response), OK);
	CHECK_STR(response.locale.language, "zh");
	CHECK(response.locale.automatic);
	CHECK(locale_is("zh", true));

	/* The user chooses on the watch: the phone's is refused, with whatever is beside it */
	choose_language("de", true);
	before = *get_settings();
	CHECK_STR(before.locale.language, "de");
	CHECK(!before.locale.automatic);
	count = locale_count();
	CHECK_EQ(set_settings(&change, &response), DENIED);
	change.locale.has_hour12 = true;
	change.locale.hour12 = !before.locale.hour12;
	change.has_display = true;
	change.display.has_brightness = true;
	change.display.brightness = before.display.brightness == 60 ? 61 : 60;
	change.has_goals = true;
	change.goals.has_steps = true;
	change.goals.steps = before.goals.steps + 1;
	CHECK_EQ(set_settings(&change, &response), DENIED);
	/* The language in use is no other matter */
	strcpy(change.locale.language, "de");
	CHECK_EQ(set_settings(&change, &response), DENIED);
	osal_sleep_ms(100);
	CHECK(same_settings(get_settings(), &before));
	CHECK_EQ(locale_count(), count);
	/* What no watch takes is no matter of who has chosen: the language, or a value beside it */
	change.display.brightness = 101;
	CHECK_EQ(set_settings(&change, &response), INVALID);
	change = phone_language("tlh");
	CHECK_EQ(set_settings(&change, &response), INVALID);
	/* The rest may be set all the same */
	change = (jcp_Settings)jcp_Settings_init_zero;
	change.has_locale = true;
	change.locale.has_hour12 = true;
	change.locale.hour12 = !before.locale.hour12;
	CHECK_EQ(set_settings(&change, &response), OK);
	CHECK_EQ(response.locale.hour12, !before.locale.hour12);
	CHECK(locale_is("de", false));

	/* What the user chooses on the phone comes with whose it is, and nobody hears of a half */
	for (int i = 0; i < 4; i++) {
		change = phone_language(i % 2 == 0 ? "zh" : "en");
		change.locale.has_automatic = true;
		change.locale.automatic = i >= 2;
		count = locale_count();
		CHECK_EQ(set_settings(&change, &response), OK);
		CHECK_STR(response.locale.language, change.locale.language);
		CHECK_EQ(response.locale.automatic, change.locale.automatic);
		CHECK(locale_is(change.locale.language, i >= 2));
		CHECK_EQ(locale_count(), count + 1);
	}

	/* Back to the phone's: the language stays until the phone says its own */
	choose_language("de", true);
	change = (jcp_Settings)jcp_Settings_init_zero;
	change.has_locale = true;
	change.locale.has_automatic = true;
	change.locale.automatic = true;
	CHECK_EQ(set_settings(&change, &response), OK);
	CHECK(locale_is("de", true));
	change = phone_language("zh");
	CHECK_EQ(set_settings(&change, &response), OK);
	CHECK(locale_is("zh", true));
	phone_leave();
	link_set_known(false);
	osal_sleep_ms(100);
}

/*
 * The phone's language goes with the phone, in one step, and one that the user has chosen stays.
 * Either way the next phone begins with its own, and what the user chooses without one stays
 */
void test_language_forgotten(void)
{
	jcp_Settings change = phone_language("zh");
	uint32_t count;

	CHECK(locale_is("en", true));
	for (int i = 0; i < 2; i++) {
		bool chosen = i == 1;

		link_set_known(true);
		phone_hello();
		CHECK_EQ(set_settings(&change, &change), OK);
		if (chosen)
			choose_language("de", true);
		phone_leave();
		osal_sleep_ms(100);
		CHECK_EQ(link_state(), DC_PHONE_AWAY);
		CHECK(locale_is(chosen ? "de" : "zh", !chosen));
		count = locale_count();
		link_set_known(false);
		osal_sleep_ms(100);
		CHECK_EQ(link_state(), DC_PHONE_NONE);
		CHECK(locale_is(chosen ? "de" : "en", true));
		CHECK_EQ(locale_count(), count + 1);

		choose_language("zh", false);
		osal_sleep_ms(100);
		CHECK(locale_is("zh", true));
		change = phone_language("zh");
	}

	/* The watch speaks its default already: nothing to say */
	choose_language("en", false);
	link_set_known(true);
	osal_sleep_ms(100);
	count = locale_count();
	link_set_known(false);
	osal_sleep_ms(100);
	CHECK(locale_is("en", true));
	CHECK_EQ(locale_count(), count);

	/* Chosen just as the phone went: the choice comes last, and stays */
	link_set_known(true);
	link_set_known(false);
	choose_language("de", true);
	osal_sleep_ms(100);
	CHECK(locale_is("de", true));

	/* A phone that goes by itself */
	link_set_known(true);
	phone_hello();
	change = phone_language("zh");
	CHECK_EQ(set_settings(&change, &change), OK);
	CHECK_EQ(phone_call(0, 4, NULL, NULL, NULL, NULL), OK);
	CHECK_EQ(phone_ended(1000), FORGOTTEN);
	osal_sleep_ms(100);
	CHECK_EQ(link_state(), DC_PHONE_NONE);
	CHECK(locale_is("en", true));
}

/*
 * A start with a language the user has chosen while there was a phone, and without that phone:
 * nothing happens until the link has read its bonds, and then the language stays
 */
void test_language_start(void)
{
	struct dc_phone_link link = { .state = DC_PHONE_UNAVAILABLE };

	dc_publish(&dc_phone_link, &link, sizeof(link));
	choose_language("de", true);
	osal_sleep_ms(100);
	CHECK(locale_is("de", false));
	link.state = DC_PHONE_NONE;
	dc_publish(&dc_phone_link, &link, sizeof(link));
	osal_sleep_ms(100);
	CHECK(locale_is("de", true));
	choose_language("en", false);
}

/* ---------------------------------------------------------------- the phone */

static osal_sem_t s_found;
static dc_exec_t s_finder;
static int s_found_status[8];
static int s_found_count;

static void on_found(int status, const void *result, void *user)
{
	(void)result;
	(void)user;
	if (s_found_count < 8)
		s_found_status[s_found_count++] = status;
	osal_sem_post(s_found);
}

static void find(uint8_t seconds)
{
	const struct dc_phone_find a = { .seconds = seconds };

	if (s_finder == NULL) {
		s_finder = dc_exec_create_workq(osal_workq_create("finder", 4096, 5));
		s_found = osal_sem_create(0, 8);
	}
	CHECK_EQ(dc_call(&dc_phone_find, &a, sizeof(a), s_finder, on_found, NULL, 60000, NULL),
		 DC_OK);
	osal_sleep_ms(1);
}

/* Wait for one: its status, or 1 without one */
static int found(uint32_t timeout_ms)
{
	uint32_t start = osal_time_ms();

	while (s_found_count == 0 && osal_time_ms() - start < timeout_ms)
		phone_listen(10);
	if (s_found_count == 0)
		return 1;
	s_found_count--;
	(void)osal_sem_wait(s_found, OSAL_NO_WAIT);
	return s_found_status[s_found_count];
}

static void answer_ring(uint16_t id, uint8_t status)
{
	phone_send(0, &(struct vector_header){ RESPONSE, status, 5, 1, id }, NULL, 0);
}

void test_ring(void)
{
	const struct phone_message *m;
	jcp_RingRequest r;
	uint16_t id, ids[4];
	uint32_t start;

	/* Nobody there */
	find(10);
	CHECK_EQ(found(10), DC_ENODATA);
	phone_connect();
	find(10);
	CHECK_EQ(found(10), DC_ENODATA);
	phone_leave();
	phone.can_ring = false;
	phone_hello();
	find(10);
	CHECK_EQ(found(10), DC_ENODATA);
	phone_leave();
	phone.can_ring = true;

	phone_hello();
	find(61);
	CHECK_EQ(found(10), DC_EINVAL);
	find(60);
	m = phone_request(100);
	CHECK(m != NULL && m->service == 5 && m->method == 1 && m->id != 0);
	if (m == NULL)
		return;
	CHECK(phone_decode(m, jcp_RingRequest_fields, &r));
	CHECK_EQ(r.duration_s, 60);
	/* An answer to something else is none, and one that comes twice is one */
	answer_ring((uint16_t)(m->id + 1), OK);
	phone_send(0, &(struct vector_header){ RESPONSE, 0, 5, 2, m->id }, NULL, 0);
	CHECK_EQ(found(100), 1);
	id = m->id;
	answer_ring(id, OK);
	answer_ring(id, DENIED);
	CHECK_EQ(found(100), DC_OK);
	CHECK_EQ(found(100), 1);
	/* 0 stops it, and is sent like any */
	find(0);
	m = phone_request(100);
	CHECK(m != NULL && m->len == 0 && m->id != id);
	answer_ring(m->id, DENIED);
	CHECK_EQ(found(100), DC_EBUSY);
	/* A status of a later version is a refusal */
	find(5);
	m = phone_request(100);
	answer_ring(m->id, 77);
	CHECK_EQ(found(100), DC_EBUSY);

	/* No answer in 10 s, and one after that comes too late for anybody */
	start = osal_time_ms();
	find(5);
	m = phone_request(100);
	CHECK(m != NULL);
	id = m->id;
	CHECK_EQ(found(20000), DC_ETIMEOUT);
	CHECK(osal_time_ms() - start >= 10000 && osal_time_ms() - start < 10100);
	answer_ring(id, OK);
	CHECK_EQ(found(100), 1);

	/* As many as may wait, and one more */
	for (int i = 0; i < 5; i++)
		find((uint8_t)(i + 1));
	CHECK_EQ(found(1), DC_EBUSY);
	for (int i = 0; i < 4; i++) {
		m = phone_request(100);
		CHECK(m != NULL && phone_decode(m, jcp_RingRequest_fields, &r));
		CHECK_EQ(r.duration_s, i + 1);
		ids[i] = m->id;
	}
	answer_ring(ids[2], OK);
	CHECK_EQ(found(100), DC_OK);
	/* The phone goes: they will not be answered */
	phone_leave();
	for (int i = 0; i < 3; i++)
		CHECK_EQ(found(10), DC_ENODATA);
	CHECK_EQ(found(10), 1);

	/* No more wait with the phone than it said may; the rest wait here */
	phone.max_requests = 1;
	phone_hello();
	find(1);
	find(2);
	m = phone_request(100);
	CHECK(m != NULL);
	id = m->id;
	CHECK(phone_request(100) == NULL);
	answer_ring(id, OK);
	CHECK_EQ(found(100), DC_OK);
	m = phone_request(100);
	CHECK(m != NULL && phone_decode(m, jcp_RingRequest_fields, &r));
	CHECK_EQ(r.duration_s, 2);
	answer_ring(m->id, OK);
	CHECK_EQ(found(100), DC_OK);
	phone_leave();
	phone_defaults();

	/* The 10 s are over while the watch waits for the radio, and nothing comes after that */
	phone.window = 127;
	phone.packet = 20;
	phone_hello();
	phone.credits = false;
	start = osal_time_ms();
	find(5);
	CHECK(phone_request(100) != NULL);
	osal_sleep_ms(9900 - (osal_time_ms() - start));
	while (link_janus.count < LINK_PACKETS &&
	       phone_packets.tx_flying < phone_packets.tx_window) {
		(void)phone_ask(4, 1, NULL, NULL);
		osal_sleep_ms(1);
	}
	CHECK_EQ(link_janus.count, LINK_PACKETS);
	osal_sleep_ms(10100 - (osal_time_ms() - start));
	CHECK_EQ(found(100), DC_ETIMEOUT);
	phone_leave();
	phone_defaults();
}

void test_forget(void)
{
	struct dc_phone_link l;

	link_janus.forgotten = 0;
	phone_hello();
	CHECK_EQ(phone_call(0, 4, NULL, NULL, NULL, NULL), OK);
	CHECK_EQ(phone_ended(1000), FORGOTTEN);
	CHECK_EQ(link_janus.forgotten, 1);
	CHECK_EQ(dc_read(&dc_phone_link, &l, sizeof(l)), DC_OK);
	CHECK_EQ(l.state, DC_PHONE_NONE);
	CHECK_STR(l.name, "");
	link_set_known(true);

	/* One that is gone as soon as it has the answer is forgotten all the same */
	phone_hello();
	link_janus.cut_after = 2;
	CHECK_EQ(phone_call(0, 4, NULL, NULL, NULL, NULL), OK);
	osal_sleep_ms(100);
	CHECK(!link_is_open(&link_janus));
	CHECK_EQ(link_janus.forgotten, 2);
	CHECK_EQ(dc_read(&dc_phone_link, &l, sizeof(l)), DC_OK);
	CHECK_EQ(l.state, DC_PHONE_NONE);
	link_set_known(true);
}

/* A key for the serial service, as the link gives it, and none before Hello or if it has none */
void test_update(void)
{
	static const uint8_t boot[] = { 0xc0, 1, 2, 3, 4, 5 };
	jcp_BeginUpdateResponse r;

	link_janus.keys = 0;
	link_janus.key_rc = 600;
	memcpy(link_janus.boot, boot, sizeof(boot));
	phone_connect();
	CHECK_EQ(phone_call(0x21, 1, NULL, NULL, NULL, NULL), NOT_READY);
	phone_leave();
	phone_hello();
	CHECK_EQ(link_janus.keys, 0);
	for (int n = 1; n <= 2; n++) {
		CHECK_EQ(phone_call(0x21, 1, NULL, NULL, jcp_BeginUpdateResponse_fields, &r), OK);
		CHECK_EQ(r.key.size, 32);
		CHECK(r.key.bytes[0] == n && r.key.bytes[31] == n);
		CHECK(r.boot_address.size == 6 && memcmp(r.boot_address.bytes, boot, 6) == 0);
		CHECK_EQ(r.valid_s, 600);
	}
	/* A link that has no address of its own */
	memset(link_janus.boot, 0, sizeof(link_janus.boot));
	CHECK_EQ(phone_call(0x21, 1, NULL, NULL, jcp_BeginUpdateResponse_fields, &r), OK);
	CHECK_EQ(r.boot_address.size, 0);
	CHECK_EQ(phone_call(0x21, 2, NULL, NULL, NULL, NULL), UNKNOWN);
	link_janus.key_rc = -EIO;
	CHECK_EQ(phone_call(0x21, 1, NULL, NULL, NULL, NULL), FAILED);
	CHECK_EQ(link_janus.keys, 3);
	phone_leave();
}
