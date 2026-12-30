// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * What a phone hears of by itself: only what it asked for, once at first, then as often as it wants
 * at most, and always the latest value.
 */
#include "harness.h"
#include "phone.h"

#include "datacenter/topics/phone.h"
#include "datacenter/topics/power.h"
#include "datacenter/topics/settings.h"
#include "janus/drivers/emul_eta4662.h"
#include "janus/drivers/sim_health.h"
#include "sim_vbat.h"

#include <zephyr/drivers/adc/adc_emul.h>

#include <string.h>

enum {
	DEVICE = 1,
	ACTIVITY = 3,
	SETTINGS = 4
};

struct wish {
	uint32_t service, interval_ms;
};

/* Ask for these: whether the watch has accepted as many, in response */
static int subscribe(const struct wish *w, size_t count, jcp_SubscribeResponse *response)
{
	jcp_SubscribeRequest r = jcp_SubscribeRequest_init_zero;

	r.subscriptions_count = (pb_size_t)count;
	for (size_t i = 0; i < count; i++) {
		r.subscriptions[i].service = w[i].service;
		r.subscriptions[i].min_interval_ms = w[i].interval_ms;
	}
	return phone_call(0, 2, jcp_SubscribeRequest_fields, &r, jcp_SubscribeResponse_fields,
			  response);
}

static void set_goal(uint32_t steps)
{
	const struct dc_settings_health_set a = {
		.mask = 1u << DC_HEALTH_STEP_GOAL,
		.v.step_goal = steps,
	};

	CHECK_EQ(test_command(&dc_settings_health_set, &a, sizeof(a)), DC_OK);
}

/* The goal in the next settings event within so many ms, or 0 without one */
static uint32_t goal_event(uint32_t timeout_ms)
{
	const struct phone_message *m = phone_event(SETTINGS, timeout_ms);
	jcp_Settings s;

	if (m == NULL)
		return 0;
	CHECK_EQ(m->method, 0x8001);
	CHECK_EQ(m->id, 0);
	CHECK_EQ(m->status, 0);
	CHECK_EQ(m->channel, 0);
	CHECK(phone_decode(m, jcp_Settings_fields, &s));
	return s.goals.steps;
}

/* The goal in the next event of the day's activity within so many ms, or 0 without one */
static uint32_t today_event(uint32_t timeout_ms)
{
	const struct phone_message *m = phone_event(ACTIVITY, timeout_ms);
	jcp_Today t;

	if (m == NULL)
		return 0;
	CHECK_EQ(m->method, 0x8001);
	CHECK(phone_decode(m, jcp_Today_fields, &t));
	return t.step_goal;
}

/* Who sets the clock in the next settings event: 1 for the phone, or -1 without an event */
static int automatic_event(uint32_t timeout_ms)
{
	const struct phone_message *m = phone_event(SETTINGS, timeout_ms);
	jcp_Settings s;

	if (m == NULL)
		return -1;
	CHECK_EQ(m->method, 0x8001);
	CHECK(phone_decode(m, jcp_Settings_fields, &s));
	CHECK(s.has_time && s.time.has_automatic);
	return s.time.automatic;
}

/* The language in the next settings event within so many ms, or "" without one, and whose it is */
static const char *language_event(uint32_t timeout_ms, bool *automatic)
{
	const struct phone_message *m = phone_event(SETTINGS, timeout_ms);
	static jcp_Settings s;

	if (m == NULL)
		return "";
	CHECK_EQ(m->method, 0x8001);
	CHECK(phone_decode(m, jcp_Settings_fields, &s));
	CHECK(s.has_locale && s.locale.has_language && s.locale.has_automatic);
	*automatic = s.locale.automatic;
	return s.locale.language;
}

/* For how long the watch goes on, in its next word on that within so many ms, or -1 without one */
static int locating_event(uint32_t timeout_ms)
{
	const struct phone_message *m = phone_event(DEVICE, timeout_ms);
	jcp_Locating l;

	if (m == NULL)
		return -1;
	CHECK_EQ(m->method, 0x8002);
	CHECK(phone_decode(m, jcp_Locating_fields, &l));
	return (int)l.remaining_s;
}

void test_events_asked(void)
{
	static const struct wish all[] = { { DEVICE, 1500 }, { ACTIVITY, 60000 }, { SETTINGS, 0 } };
	static const struct wish odd[] = {
		{ 0, 1 },	    { 2, 5000 },	{ 77, 5000 },
		{ SETTINGS, 2000 }, { SETTINGS, 3000 }, { ACTIVITY, UINT32_MAX },
	};
	const struct phone_message *m;
	jcp_SubscribeResponse r;
	jcp_Battery battery;
	jcp_Today today;

	phone_hello();
	/* Nothing by itself */
	set_goal(2001);
	phone_listen(3000);
	CHECK_EQ(goal_event(0), 0);

	/* Each value once, at once; and never more often than once a second */
	CHECK_EQ(subscribe(all, 3, &r), 0);
	CHECK_EQ(r.subscriptions_count, 3);
	CHECK_EQ(r.subscriptions[0].service, DEVICE);
	CHECK_EQ(r.subscriptions[0].min_interval_ms, 1500);
	CHECK_EQ(r.subscriptions[1].service, ACTIVITY);
	CHECK_EQ(r.subscriptions[1].min_interval_ms, 60000);
	CHECK_EQ(r.subscriptions[2].service, SETTINGS);
	CHECK_EQ(r.subscriptions[2].min_interval_ms, CONFIG_JANUS_COMPANION_EVENT_MIN_MS);
	phone_listen(50);
	m = phone_event(DEVICE, 0);
	CHECK(m != NULL && phone_decode(m, jcp_Battery_fields, &battery));
	CHECK_EQ(locating_event(0), 0);
	m = phone_event(ACTIVITY, 0);
	CHECK(m != NULL && phone_decode(m, jcp_Today_fields, &today));
	CHECK_EQ(today.step_goal, 2001);
	CHECK_EQ(goal_event(0), 2001);
	phone_listen(3000);
	CHECK(phone_event(DEVICE, 0) == NULL);
	CHECK(phone_event(ACTIVITY, 0) == NULL);
	CHECK_EQ(goal_event(0), 0);

	/* The list is replaced: what is not in it any more is over, what is in it comes anew */
	CHECK_EQ(subscribe(odd, DC_ARRAY_SIZE(odd), &r), 0);
	CHECK_EQ(r.subscriptions_count, 2);
	CHECK_EQ(r.subscriptions[0].service, ACTIVITY);
	CHECK(r.subscriptions[0].min_interval_ms >= UINT32_MAX - 1);
	CHECK_EQ(r.subscriptions[1].service, SETTINGS);
	CHECK_EQ(r.subscriptions[1].min_interval_ms, 3000);
	CHECK_EQ(goal_event(100), 2001);
	CHECK(phone_event(ACTIVITY, 100) != NULL);
	CHECK(phone_event(DEVICE, 100) == NULL);
	CHECK_EQ(subscribe(NULL, 0, &r), 0);
	CHECK_EQ(r.subscriptions_count, 0);
	set_goal(2002);
	phone_listen(5000);
	CHECK_EQ(goal_event(0), 0);
	phone_leave();

	/* Of one session only */
	phone_hello();
	set_goal(2003);
	phone_listen(3000);
	CHECK_EQ(goal_event(0), 0);
	phone_leave();
}

/* Many changes are one event, with the last of them, when the time is over */
void test_events_together(void)
{
	static const struct wish w[] = { { ACTIVITY, 5000 } };
	jcp_SubscribeResponse r;
	uint32_t first_ms, sent;

	set_goal(3000);
	phone_hello();
	CHECK_EQ(subscribe(w, 1, &r), 0);
	CHECK_EQ(today_event(100), 3000);
	first_ms = osal_time_ms();
	sent = link_janus.sent;
	for (uint32_t i = 1; i <= 40; i++) {
		set_goal(3000 + i);
		phone_listen(100);
	}
	CHECK_EQ(today_event(0), 0);
	CHECK_EQ(link_janus.sent, sent);
	CHECK_EQ(today_event(5000), 3040);
	CHECK(osal_time_ms() - first_ms >= 5000 - 20 && osal_time_ms() - first_ms <= 5000 + 20);
	/* That was all */
	CHECK_EQ(today_event(12000), 0);
	/* After a quiet while the next one comes at once */
	first_ms = osal_time_ms();
	set_goal(3050);
	CHECK_EQ(today_event(100), 3050);
	CHECK(osal_time_ms() - first_ms < 20);
	/* One that is back where it was when the time is over is no change */
	set_goal(3051);
	set_goal(3050);
	CHECK_EQ(today_event(12000), 0);
	/* What the phone has set itself comes back to it like any other */
	{
		jcp_Settings s = jcp_Settings_init_zero;

		s.has_goals = true;
		s.goals.has_steps = true;
		s.goals.steps = 3060;
		CHECK_EQ(phone_call(4, 2, jcp_Settings_fields, &s, jcp_Settings_fields, &s), 0);
		CHECK_EQ(today_event(100), 3060);
	}
	phone_leave();
}

/* A phone that gives no credit gets the latest value once it does, not all of them */
void test_events_waiting(void)
{
	static const struct wish w[] = { { ACTIVITY, 0 } };
	jcp_SubscribeResponse r;
	size_t heap;

	set_goal(4000);
	phone.window = 1;
	phone_hello();
	CHECK_EQ(subscribe(w, 1, &r), 0);
	CHECK_EQ(today_event(100), 4000);
	phone_credit();
	phone.credits = false;
	/* This one takes all of the window */
	set_goal(4001);
	CHECK_EQ(today_event(2000), 4001);
	heap = osal_heap_used();
	for (uint32_t i = 2; i <= 50; i++) {
		set_goal(4000 + i);
		osal_sleep_ms(1100);
	}
	CHECK_EQ(osal_heap_used(), heap);
	/* The one that waited in the channel is as old as the wait, the next is the latest */
	phone.credits = true;
	phone_credit();
	CHECK_EQ(today_event(100), 4002);
	CHECK_EQ(today_event(1200), 4050);
	CHECK_EQ(today_event(5000), 0);
	phone_leave();
}

void test_events_values(void)
{
	static const struct wish w[] = { { DEVICE, 0 }, { ACTIVITY, 0 } };
	const struct phone_message *m;
	jcp_SubscribeResponse r;
	jcp_Battery battery = jcp_Battery_init_zero;
	jcp_Today today = jcp_Today_init_zero;
	uint32_t steps, count = 60000;

	sim_health_set(70, count, true);
	osal_sleep_ms(CONFIG_JANUS_HEALTH_POLL_S * 1000 + 10);
	phone_hello();
	CHECK_EQ(subscribe(w, 2, &r), 0);
	m = phone_event(DEVICE, 100);
	CHECK(m != NULL && phone_decode(m, jcp_Battery_fields, &battery));
	CHECK(!battery.external_power);
	CHECK_EQ(locating_event(100), 0);
	m = phone_event(ACTIVITY, 100);
	CHECK(m != NULL && phone_decode(m, jcp_Today_fields, &today));
	steps = today.steps;

	/* On the charger */
	emul_eta4662_input(SIM_CHARGER, true, EMUL_ETA4662_CHARGING);
	m = phone_event(DEVICE, 3000);
	CHECK(m != NULL && phone_decode(m, jcp_Battery_fields, &battery));
	CHECK(battery.external_power);
	emul_eta4662_input(SIM_CHARGER, false, EMUL_ETA4662_CHARGING);
	m = phone_event(DEVICE, 3000);
	CHECK(m != NULL);

	sim_health_set(70, count + 55, true);
	do {
		m = phone_event(ACTIVITY, CONFIG_JANUS_HEALTH_POLL_S * 1000 + 1100);
		CHECK(m != NULL && phone_decode(m, jcp_Today_fields, &today));
	} while (m != NULL && today.steps == steps);
	CHECK_EQ(today.steps, steps + 55);
	phone_leave();
}

static void locate(uint32_t seconds)
{
	const jcp_LocateRequest r = { .duration_s = seconds };

	CHECK_EQ(phone_call(DEVICE, 2, jcp_LocateRequest_fields, &r, NULL, NULL), 0);
}

/*
 * The phone hears when its search for the watch begins and how it ends, at once, also one in the
 * background that wants to hear of the battery four times an hour
 */
void test_events_locate(void)
{
	static const struct wish w[] = { { DEVICE, 900000 } };
	jcp_SubscribeResponse r;
	uint32_t start;

	phone_hello();
	CHECK_EQ(subscribe(w, 1, &r), 0);
	CHECK_EQ(r.subscriptions_count, 1);
	CHECK_EQ(r.subscriptions[0].min_interval_ms, 900000);
	CHECK(phone_event(DEVICE, 100) != NULL);
	CHECK_EQ(locating_event(100), 0);

	/* The user of the watch has found it */
	locate(20);
	CHECK_EQ(locating_event(100), 20);
	CHECK_EQ(locating_event(3000), -1);
	locate(25);
	CHECK_EQ(locating_event(100), 25);
	start = osal_time_ms();
	CHECK_EQ(test_command(&dc_phone_locate_stop, NULL, 0), DC_OK);
	CHECK_EQ(locating_event(100), 0);
	CHECK(osal_time_ms() - start < 20);

	/* Nobody has, and the phone gives up */
	locate(2);
	CHECK_EQ(locating_event(100), 2);
	CHECK_EQ(locating_event(2100), 0);
	locate(5);
	CHECK_EQ(locating_event(100), 5);
	locate(0);
	CHECK_EQ(locating_event(100), 0);

	/* A phone that comes back meanwhile */
	locate(10);
	phone_leave();
	osal_sleep_ms(4500);
	phone_hello();
	CHECK_EQ(subscribe(w, 1, &r), 0);
	CHECK(phone_event(DEVICE, 100) != NULL);
	CHECK_EQ(locating_event(100), 6);
	CHECK_EQ(locating_event(6000), 0);
	phone_leave();
}

/*
 * A user who has turned the switch waits for what comes of it: every change of a setting goes out
 * at once, also to a phone that wants to hear of them four times an hour. A new zone alone is no
 * change of what a phone knows of the settings
 */
void test_events_automatic(void)
{
	static const struct wish w[] = { { SETTINGS, 900000 } };
	struct dc_settings_time_set a = { .mask = 1u << DC_TIME_AUTOMATIC };
	jcp_SubscribeResponse r;
	uint32_t start;

	link_set_known(true);
	phone_hello();
	CHECK_EQ(subscribe(w, 1, &r), 0);
	CHECK_EQ(r.subscriptions_count, 1);
	CHECK_EQ(r.subscriptions[0].min_interval_ms, 900000);
	CHECK_EQ(automatic_event(100), 1);

	start = osal_time_ms();
	for (int i = 0; i < 4; i++) {
		a.v.automatic = i & 1;
		CHECK_EQ(test_command(&dc_settings_time_set, &a, sizeof(a)), DC_OK);
		CHECK_EQ(automatic_event(100), i & 1);
	}
	CHECK(osal_time_ms() - start < 50);
	CHECK_EQ(automatic_event(2000), -1);
	set_goal(6000);
	CHECK_EQ(automatic_event(100), 1);

	a.mask = 1u << DC_TIME_ZONE;
	strcpy(a.v.zone, "Europe/Paris");
	CHECK_EQ(test_command(&dc_settings_time_set, &a, sizeof(a)), DC_OK);
	CHECK_EQ(automatic_event(2000), -1);
	strcpy(a.v.zone, "Europe/London");
	CHECK_EQ(test_command(&dc_settings_time_set, &a, sizeof(a)), DC_OK);
	phone_leave();
}

/* A language chosen on the watch and whose it is now come in one event, and so does the way back */
void test_events_language(void)
{
	static const struct wish w[] = { { SETTINGS, 0 } };
	struct dc_settings_locale_set a = {
		.mask = 1u << DC_LOCALE_LANGUAGE | 1u << DC_LOCALE_AUTOMATIC,
		.v = { .language = "zh" },
	};
	jcp_SubscribeResponse r;
	bool automatic = false;

	link_set_known(true);
	phone_hello();
	CHECK_EQ(subscribe(w, 1, &r), 0);
	CHECK_STR(language_event(100, &automatic), "en");
	CHECK(automatic);
	CHECK_EQ(test_command(&dc_settings_locale_set, &a, sizeof(a)), DC_OK);
	CHECK_STR(language_event(2000, &automatic), "zh");
	CHECK(!automatic);
	CHECK_STR(language_event(2000, &automatic), "");
	a.mask = 1u << DC_LOCALE_AUTOMATIC;
	a.v.automatic = 1;
	CHECK_EQ(test_command(&dc_settings_locale_set, &a, sizeof(a)), DC_OK);
	CHECK_STR(language_event(2000, &automatic), "zh");
	CHECK(automatic);
	CHECK_STR(language_event(2000, &automatic), "");
	phone_leave();
}
