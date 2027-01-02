// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The heart rate from one end to the other (testcase.yaml, janus.services.heart_sim): the simulated
 * sensor's light (drivers/sensor/sim_pulse.c), its backend with the accelerometer's movement, the
 * pulse, the service and the topics, and nothing in place of any of them. test_heart.c has the
 * service's own cases with a sensor that does as it is told.
 */
#include "harness.h"

#include "health/heart_hw.h"
#include "services/services.h"

#include "datacenter/topics/health.h"
#include "datacenter/topics/power.h"
#include "datacenter/topics/settings.h"
#include "datacenter/topics/system.h"
#include "datacenter/topics/time.h"
#include "janus/drivers/sim_pulse.h"

#include <zephyr/kernel.h>

#include <errno.h>
#include <stdlib.h>
#include <string.h>

/* 2027-03-01 10:00 UTC */
#define T_10H  1803895200u
#define MINUTE 60000u

static struct sim_pulse s_arm = { .rate = 72, .strength = 20, .noise = 20, .skin = true };

static struct {
	uint32_t rates;
	struct dc_health_hr hr;
} s_told;

static void on_rate(const struct dc_topic *t, const void *data, void *user)
{
	(void)t;
	(void)user;
	s_told.rates++;
	memcpy(&s_told.hr, data, sizeof(s_told.hr));
	CHECK(s_told.hr.confidence >= 50 && abs(s_told.hr.bpm - s_arm.rate) <= 3);
}

static bool is_lit(void)
{
	struct sim_pulse rule;

	return sim_pulse_get(&rule);
}

static uint8_t state_now(void)
{
	struct dc_health_hr_measure m = { .state = 0xff };

	CHECK_EQ(dc_read(&dc_health_hr_measure, &m, sizeof(m)), DC_OK);
	return m.state;
}

/* How long it takes until the state is that one, in ms, and most_ms if it does not get there */
static uint32_t wait_for(uint8_t state, uint32_t most_ms)
{
	uint32_t t0 = osal_time_ms();

	while (state_now() != state && osal_time_ms() - t0 < most_ms)
		osal_sleep_ms(50);
	CHECK_EQ(state_now(), state);
	return osal_time_ms() - t0;
}

static void screen(bool lit)
{
	const struct dc_system_screen s = { .state = lit ? DC_SCREEN_ON : DC_SCREEN_OFF };

	CHECK_EQ(dc_publish(&dc_system_screen, &s, sizeof(s)), DC_OK);
}

static void live(bool on)
{
	const struct dc_health_hr_live a = { .on = on };

	CHECK_EQ(test_call(&dc_health_hr_live, &a, sizeof(a)), DC_OK);
	osal_sleep_ms(50);
}

static void setting(bool on)
{
	const struct dc_settings_heart_set a = { .mask = 1u << DC_HEART_ON, .v.on = on };

	CHECK_EQ(test_call(&dc_settings_heart_set, &a, sizeof(a)), DC_OK);
}

/* The page opens, and there is a rate, the right one, for as long as it is open */
static void test_page(void)
{
	static const uint16_t rates[] = { 48, 72, 120, 180 };
	osal_workq_t q = osal_workq_create("heart told", STACK_SIZE, RUNNER_PRIO + 1);
	const struct dc_power_saver_set off = { .mask = 1u << DC_SAVER_ON };
	uint32_t ms;

	CHECK(dc_subscribe(&dc_health_hr, dc_exec_create_workq(q), on_rate, NULL) != NULL);
	osal_sleep_ms(1000);
	CHECK_EQ(test_call(&dc_power_saver_set, &off, sizeof(off)), DC_OK);
	setting(false);
	screen(true);
	CHECK(!is_lit());
	for (size_t i = 0; i < DC_ARRAY_SIZE(rates); i++) {
		s_arm.rate = rates[i];
		sim_pulse_set(&s_arm);
		s_told.rates = 0;
		live(true);
		CHECK(is_lit());
		CHECK_EQ(state_now(), DC_HR_SEARCHING);
		ms = wait_for(DC_HR_LIVE, 20000);
		osal_sleep_ms(10);
		printf("  %u a minute: after %u ms, %u at %u %%\n", rates[i], (unsigned int)ms,
		       s_told.hr.bpm, s_told.hr.confidence);
		CHECK(ms <= 12000);
		osal_sleep_ms(20000);
		CHECK_EQ(state_now(), DC_HR_LIVE);
		CHECK(s_told.rates >= 4);
		live(false);
		CHECK(!is_lit());
		CHECK_EQ(state_now(), DC_HR_IDLE);
	}
	/* The screen goes dark with the page open */
	live(true);
	CHECK(is_lit());
	screen(false);
	osal_sleep_ms(50);
	CHECK(!is_lit());
}

/* On a table, on an arm again, and with a sensor that ends */
static void test_states(void)
{
	s_arm.rate = 72;
	s_arm.skin = false;
	sim_pulse_set(&s_arm);
	s_told.rates = 0;
	screen(true);
	CHECK(wait_for(DC_HR_NOT_WORN, 10000) <= 7000);
	osal_sleep_ms(20000);
	CHECK_EQ(state_now(), DC_HR_NOT_WORN);
	CHECK_EQ(s_told.rates, 0);
	s_arm.skin = true;
	sim_pulse_set(&s_arm);
	CHECK(wait_for(DC_HR_LIVE, 20000) <= 12000);
	s_arm.error = -EIO;
	sim_pulse_set(&s_arm);
	(void)wait_for(DC_HR_FAILED, 3000);
	CHECK(!is_lit());
	s_arm.error = 0;
	sim_pulse_set(&s_arm);
	/* The next minute tries again */
	CHECK(wait_for(DC_HR_LIVE, 2 * MINUTE) <= MINUTE + 12000);
	live(false);
	screen(false);
	CHECK(!is_lit());
}

/* On an arm for an hour: a few seconds of light every ten minutes, each until there is a rate */
static void test_daily(void)
{
	const struct dc_time_set a = { .epoch = T_10H };
	struct {
		struct dc_health_history head;
		struct dc_health_hr_bucket b[8];
	} page;
	uint32_t from = T_10H, lit = 0, longest = 0, now = 0, count = 0;

	/* What was measured until now was before ten then */
	osal_sleep_ms(2000);
	CHECK_EQ(test_call(&dc_time_set, &a, sizeof(a)), DC_OK);
	setting(true);
	/* The last one is told again, with the time it turns out to have been */
	osal_sleep_ms(10);
	s_told.rates = 0;
	for (uint32_t i = 0; i < 61 * 60 * 2; i++) {
		osal_sleep_ms(500);
		now = is_lit() ? now + 500 : 0;
		lit += now != 0 ? 500 : 0;
		longest = now > longest ? now : longest;
	}
	printf("  %u rates, %u ms of light in an hour, %u ms at most\n", (unsigned int)s_told.rates,
	       (unsigned int)lit, (unsigned int)longest);
	CHECK(s_told.rates >= 5 && s_told.rates <= 6);
	CHECK(longest <= 12000);
	CHECK(!is_lit());
	CHECK(s_told.hr.at > T_10H + 2400 && s_told.hr.at < T_10H + 3700);
	CHECK_EQ(dc_query(&dc_health_hr_history, &from, sizeof(from), &page, sizeof(page), NULL),
		 DC_OK);
	for (uint16_t i = 0; i < page.head.count; i++) {
		CHECK(abs(page.b[i].mean - 72) <= 3);
		count += page.b[i].count;
	}
	CHECK_EQ(count, s_told.rates);

	/* And none on a table: two looks in an hour find that nobody wears it */
	s_arm.skin = false;
	sim_pulse_set(&s_arm);
	s_told.rates = lit = 0;
	for (uint32_t i = 0; i < 61 * 60 * 2; i++) {
		osal_sleep_ms(500);
		lit += is_lit() ? 500 : 0;
	}
	printf("  on a table %u ms\n", (unsigned int)lit);
	CHECK_EQ(s_told.rates, 0);
	CHECK(lit <= 7000);
}

static void look_at_stack(const struct k_thread *t, void *user)
{
	size_t unused = 0;

	(void)user;
	if (strcmp(k_thread_name_get((k_tid_t)t), "heart") != 0 ||
	    k_thread_stack_space_get(t, &unused) != 0)
		return;
	printf("  the sensor's thread has used %u of %u bytes of its stack\n",
	       (unsigned int)(t->stack_info.size - unused), (unsigned int)t->stack_info.size);
	CHECK(unused >= 768);
}

/* The system restarts while it measures; and what the thread has used in all of this */
static void test_stopping(void)
{
	s_arm.skin = true;
	sim_pulse_set(&s_arm);
	screen(true);
	live(true);
	(void)wait_for(DC_HR_LIVE, 20000);
	services_stopping();
	CHECK(!is_lit());
	osal_sleep_ms(2 * MINUTE);
	CHECK(!is_lit());
	k_thread_foreach(look_at_stack, NULL);
}

void test_heart_sim(void (*run)(const char *name, void (*fn)(void)))
{
	run("heart, all of it: a page", test_page);
	run("heart, all of it: not worn, and failing", test_states);
	run("heart, all of it: an hour on an arm", test_daily);
	run("heart, all of it: a restart", test_stopping);
}
