// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * wm tests: the heart rate's page (wm/heart/), its controller called as the app manager calls it
 * and its page built by the page manager, with the test in the place of the health service: it
 * publishes what the sensor does and the readings, takes health/hr_live and answers
 * health/hr_history. When the service is asked to measure and how long the screen is held for that,
 * what the topics of the surface say of a reading, its age, a day and a week, and what the page
 * makes of them in each state, language and clock.
 *
 * test_registry.c has the surface without a sensor, as it comes first.
 */
#include "harness.h"
#include "settings_pages.h"

#include "datacenter/datacenter.h"
#include "datacenter/topics/health.h"
#include "datacenter/topics/settings.h"
#include "datacenter/topics/system.h"
#include "datacenter/topics/time.h"
#include "gui/gui.h"
#include "heart/heart.h"
#include "wm/display.h"
#include "wm/input.h"
#include "wm/navigation.h"
#include "wm/page_manager.h"

#include <string.h>

/* 2026-12-23, a Wednesday, 00:00 in China */
#define ZONE	 480
#define MIDNIGHT (20810u * 86400u - ZONE * 60u)
#define DATE	 20261223u
#define MINUTE	 60u
#define HOUR	 3600u
#define DAY	 86400u
/* From one part of the Scroll to the next, and how far it goes */
#define PART 392
#define END  784

/* The service's side of health/hr_history and of health/hr_live */
#define MOST 100
static struct {
	struct dc_health_hr_bucket buckets[MOST];
	uint16_t count;
	int status;
	unsigned int asks;
} s_history;
static struct {
	/* How often it was asked, and the last time for what */
	unsigned int asks;
	uint8_t on;
} s_live;

static int on_history(const void *key, void *buf, size_t size, size_t *len, void *user)
{
	struct dc_health_history head = { .id = 7 };
	size_t room = (size - sizeof(head)) / sizeof(struct dc_health_hr_bucket);
	uint8_t *out = (uint8_t *)buf + sizeof(head);
	uint32_t from;

	(void)user;
	memcpy(&from, key, sizeof(from));
	s_history.asks++;
	if (s_history.status != DC_OK)
		return s_history.status;
	for (uint16_t i = 0; i < s_history.count; i++) {
		const struct dc_health_hr_bucket *b = &s_history.buckets[i];

		if (b->start < from)
			continue;
		if (head.count == room) {
			head.more = 1;
			head.next = b->start;
			break;
		}
		memcpy(out + head.count++ * sizeof(*b), b, sizeof(*b));
	}
	memcpy(buf, &head, sizeof(head));
	*len = sizeof(head) + head.count * sizeof(struct dc_health_hr_bucket);
	return DC_OK;
}

static void on_live(dc_call_t call, const void *args, void *user)
{
	(void)user;
	s_live.asks++;
	s_live.on = ((const struct dc_health_hr_live *)args)->on;
	dc_reply(call, DC_OK, NULL);
}

static void measured(uint32_t start, uint8_t low, uint8_t high)
{
	if (s_history.count < MOST)
		s_history.buckets[s_history.count++] =
			(struct dc_health_hr_bucket){ .start = start,
						      .utc_offset_min = ZONE,
						      .low = low,
						      .high = high,
						      .mean = low,
						      .count = 1 };
}

static void sensor(uint8_t state)
{
	const struct dc_health_hr_measure m = { .state = state };

	CHECK_EQ(dc_publish(&dc_health_hr_measure, &m, sizeof(m)), DC_OK);
	run_for(20);
}

static void rate_is(uint16_t bpm, uint32_t at)
{
	const struct dc_health_hr r = { .bpm = bpm, .confidence = 90, .at = at };

	CHECK_EQ(dc_publish(&dc_health_hr, &r, sizeof(r)), DC_OK);
	run_for(20);
}

static void day_is(const struct dc_health_hr_day *day)
{
	CHECK_EQ(dc_publish(&dc_health_hr_day, day, sizeof(*day)), DC_OK);
	run_for(20);
}

static void time_is(uint32_t epoch, int16_t offset)
{
	const struct dc_time_clock t = { .epoch = epoch, .utc_offset_min = offset, .month = 12 };

	CHECK_EQ(dc_publish(&dc_time_clock, &t, sizeof(t)), DC_OK);
	run_for(20);
}

static void screen(uint8_t state)
{
	const struct dc_system_screen s = { .state = state };

	CHECK_EQ(dc_publish(&dc_system_screen, &s, sizeof(s)), DC_OK);
	run_for(20);
}

static void locale(const char *language, uint8_t hour12)
{
	struct dc_settings_locale l = { .hour12 = hour12 };

	strncpy(l.language, language, sizeof(l.language) - 1);
	CHECK_EQ(dc_publish(&dc_settings_locale, &l, sizeof(l)), DC_OK);
	run_for(50);
}

/* Whether the surface has the screen stay lit beyond its usual time */
static bool held(void)
{
	return wm_display_next(false, false, 60000, 10000) != DISPLAY_TIMEOUT;
}

/* A topic of the surface has that value, as dc_format() writes it */
static void has(const char *name, const char *want, unsigned int line)
{
	uint8_t value[128];
	char text[400] = "";

	for (size_t i = 0; i < heart_desc.ntopics; i++) {
		const struct dc_topic *t = heart_desc.topics[i];

		if (strcmp(t->name, name) || t->size > sizeof(value) ||
		    dc_read(t, value, t->size) != DC_OK)
			continue;
		dc_format(t, value, text, sizeof(text));
	}
	if (strcmp(text, want)) {
		printf("  FAIL %s:%u: %s is\n  %s\n  and not\n  %s\n", __FILE__, line, name, text,
		       want);
		test_failures++;
	}
}

/* The subscriptions to what the controller follows, those of the page among them */
static void count_followers(const struct dc_topic_info *info, void *user)
{
	if (info->t == &dc_health_hr || info->t == &dc_health_hr_measure ||
	    info->t == &dc_health_hr_day || info->t == &dc_time_clock ||
	    info->t == &dc_system_screen)
		*(unsigned int *)user += info->subscribers;
}

static unsigned int followers(void)
{
	unsigned int n = 0;

	dc_foreach(count_followers, &n);
	return n;
}

/* ------------------------------------------------------------ when it measures */

static void enters(unsigned int line)
{
	unsigned int asks = s_live.asks;

	CHECK_EQ(heart_desc.system->enter(), 0);
	run_for(20);
	if (s_live.asks != asks + 1 || !s_live.on) {
		printf("  FAIL %s:%u: %u times asked, for %u\n", __FILE__, line, s_live.asks - asks,
		       s_live.on);
		test_failures++;
	}
}

static void leaves(unsigned int line)
{
	unsigned int asks = s_live.asks;

	heart_desc.system->leave();
	run_for(20);
	if (s_live.asks != asks + 1 || s_live.on || held()) {
		printf("  FAIL %s:%u: %u times asked, for %u, the screen %sheld\n", __FILE__, line,
		       s_live.asks - asks, s_live.on, held() ? "" : "not ");
		test_failures++;
	}
}

/* ms go by without a turn of the gui, as on a page where nothing moves */
static void rests(uint32_t ms)
{
	osal_sleep_ms(ms);
	run_for(10);
}

static void measures(void)
{
	unsigned int before = followers(), asks;

	/* It measures from the start, and the screen waits for that, for 45 s */
	sensor(DC_HR_IDLE);
	CHECK(!held());
	enters(__LINE__);
	CHECK(held());
	sensor(DC_HR_SEARCHING);
	rests(44500);
	CHECK(held());
	rests(600);
	CHECK(!held());
	CHECK(s_live.on);
	leaves(__LINE__);
	CHECK_EQ(followers(), before);

	/* No longer than until the first reading, whatever comes after it in this visit */
	sensor(DC_HR_IDLE);
	enters(__LINE__);
	sensor(DC_HR_SEARCHING);
	CHECK(held());
	sensor(DC_HR_LIVE);
	CHECK(!held());
	sensor(DC_HR_SEARCHING);
	sensor(DC_HR_NOT_WORN);
	CHECK(!held());

	/* In the dark the service has ended it, and nobody asks; lit again it is asked once, and
	 * the screen has its usual time, as there has been a reading */
	asks = s_live.asks;
	screen(DC_SCREEN_OFF);
	sensor(DC_HR_IDLE);
	rests(5000);
	CHECK_EQ(s_live.asks, asks);
	screen(DC_SCREEN_ON);
	CHECK_EQ(s_live.asks, asks + 1);
	CHECK(s_live.on && !held());
	screen(DC_SCREEN_ON);
	CHECK_EQ(s_live.asks, asks + 1);
	leaves(__LINE__);

	/* Another visit waits for a reading of its own. Dark before there was one, it is given
	 * back, and with the light it is another 45 s */
	enters(__LINE__);
	CHECK(held());
	rests(30000);
	screen(DC_SCREEN_OFF);
	CHECK(!held());
	screen(DC_SCREEN_ON);
	CHECK(held());
	rests(30000);
	CHECK(held());
	rests(15100);
	CHECK(!held());
	leaves(__LINE__);

	/* A wrist that is put on meanwhile is still waited for, a sensor that fails is not */
	enters(__LINE__);
	sensor(DC_HR_NOT_WORN);
	CHECK(held());
	sensor(DC_HR_FAILED);
	CHECK(!held());
	leaves(__LINE__);
	sensor(DC_HR_IDLE);
	/* And after it is left nothing holds it again, or asks */
	asks = s_live.asks;
	screen(DC_SCREEN_OFF);
	screen(DC_SCREEN_ON);
	rests(100);
	CHECK(s_live.asks == asks && !held());
}

/* ------------------------------------------------------------ what it says */

/* A reading is one of now only while the sensor says so; any other has an age */
static void now(void)
{
	sensor(DC_HR_IDLE);
	time_is(MIDNIGHT + 7 * HOUR, ZONE);
	enters(__LINE__);
	/* There has never been one */
	has("heart/now", "state=0 pace=0 known=0 age=0 hint=0", __LINE__);
	sensor(DC_HR_SEARCHING);
	has("heart/now", "state=1 pace=0 known=0 age=0 hint=1", __LINE__);
	sensor(DC_HR_LIVE);
	has("heart/now", "state=1 pace=0 known=0 age=0 hint=1", __LINE__);
	rate_is(62, MIDNIGHT + 7 * HOUR + 5);
	has("heart/now", "state=2 pace=62 known=1 age=0 hint=0", __LINE__);
	rate_is(127, MIDNIGHT + 7 * HOUR + 6);
	has("heart/now", "state=2 pace=127 known=1 age=0 hint=0", __LINE__);

	/* Of this minute, whose clock is still at its beginning, then a minute old, and more */
	sensor(DC_HR_SEARCHING);
	has("heart/now", "state=1 pace=0 known=1 age=1 hint=1", __LINE__);
	time_is(MIDNIGHT + 7 * HOUR + MINUTE, ZONE);
	has("heart/now", "state=1 pace=0 known=1 age=1 hint=1", __LINE__);
	time_is(MIDNIGHT + 7 * HOUR + 2 * MINUTE, ZONE);
	has("heart/now", "state=1 pace=0 known=1 age=2 hint=1", __LINE__);
	sensor(DC_HR_NOT_WORN);
	has("heart/now", "state=3 pace=0 known=1 age=2 hint=0", __LINE__);
	sensor(DC_HR_FAILED);
	has("heart/now", "state=4 pace=0 known=1 age=2 hint=0", __LINE__);
	/* A clock set back since, and one that nobody had set then: it is not known how old */
	time_is(MIDNIGHT + 6 * HOUR, ZONE);
	has("heart/now", "state=4 pace=0 known=1 age=3 hint=0", __LINE__);
	sensor(DC_HR_IDLE);
	rate_is(64, 0);
	has("heart/now", "state=0 pace=0 known=1 age=3 hint=0", __LINE__);
	leaves(__LINE__);
}

#define NONE "0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0"

static void history(void)
{
	struct dc_health_hr_day day = { 0 };
	unsigned int asks;

	/* Nobody has set the clock: asked again with each minute until there is a history */
	s_history.status = DC_ENODATA;
	time_is(600, 0);
	enters(__LINE__);
	has("heart/hours",
	    "from=" NONE " to=" NONE " bottom=50 middle=100 top=150 full=100 low=0 high=0 range=0 "
	    "state=0",
	    __LINE__);
	has("heart/week",
	    "before=0,0,0,0,0,0,0 today=0,0,0,0,0,0,0 bottom=50 middle=100 top=150 full=100 "
	    "resting=0 day0=1 day1=2 day2=3 day3=4 day4=5 day5=6 day6=0 state=0",
	    __LINE__);
	asks = s_history.asks;
	time_is(660, 0);
	CHECK_EQ(s_history.asks, asks + 1);

	/* Set now, and there is no reading in it */
	s_history.status = DC_OK;
	time_is(MIDNIGHT + 7 * HOUR, ZONE);
	day.day = DATE;
	day_is(&day);
	has("heart/hours",
	    "from=" NONE " to=" NONE " bottom=50 middle=100 top=150 full=100 low=0 high=0 range=0 "
	    "state=1",
	    __LINE__);
	has("heart/week",
	    "before=0,0,0,0,0,0,0 today=0,0,0,0,0,0,0 bottom=50 middle=100 top=150 full=100 "
	    "resting=0 day0=4 day1=5 day2=6 day3=0 day4=1 day5=2 day6=3 state=1",
	    __LINE__);

	/* Within the quarter nothing is asked for while nothing was measured */
	asks = s_history.asks;
	time_is(MIDNIGHT + 7 * HOUR + MINUTE, ZONE);
	sensor(DC_HR_SEARCHING);
	CHECK_EQ(s_history.asks, asks);
	/* With readings once a minute, not with each of them */
	sensor(DC_HR_LIVE);
	measured(MIDNIGHT - 900, 40, 41);
	measured(MIDNIGHT + 7 * HOUR, 72, 72);
	rate_is(72, MIDNIGHT + 7 * HOUR + MINUTE + 1);
	rate_is(71, MIDNIGHT + 7 * HOUR + MINUTE + 2);
	CHECK_EQ(s_history.asks, asks);
	time_is(MIDNIGHT + 7 * HOUR + 2 * MINUTE, ZONE);
	CHECK_EQ(s_history.asks, asks + 1);
	has("heart/hours",
	    "from=0,0,0,0,0,0,0,12,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0 "
	    "to=0,0,0,0,0,0,0,12,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0 bottom=60 middle=70 top=80 "
	    "full=20 low=72 high=72 range=0 state=2",
	    __LINE__);
	time_is(MIDNIGHT + 7 * HOUR + 3 * MINUTE, ZONE);
	CHECK_EQ(s_history.asks, asks + 1);

	/* The day's range is that of the service as soon as it says so, and that is read for */
	s_history.count = 1;
	measured(MIDNIGHT + 7 * HOUR, 61, 124);
	measured(MIDNIGHT + 9 * HOUR, 72, 72);
	day.low = 58;
	day.high = 124;
	day.resting[2] = 58;
	day.resting[5] = 61;
	day_is(&day);
	CHECK_EQ(s_history.asks, asks + 2);
	has("heart/hours",
	    "from=0,0,0,0,0,0,0,11,0,22,0,0,0,0,0,0,0,0,0,0,0,0,0,0 "
	    "to=0,0,0,0,0,0,0,74,0,22,0,0,0,0,0,0,0,0,0,0,0,0,0,0 bottom=50 middle=90 top=130 "
	    "full=80 low=58 high=124 range=1 state=2",
	    __LINE__);
	has("heart/week",
	    "before=0,11,0,0,8,0,0 today=0,0,0,0,0,0,0 bottom=50 middle=60 top=70 full=20 "
	    "resting=0 day0=4 day1=5 day2=6 day3=0 day4=1 day5=2 day6=3 state=2",
	    __LINE__);
	/* A resting rate alone is no reason to */
	day.resting[0] = 56;
	day_is(&day);
	CHECK_EQ(s_history.asks, asks + 2);
	has("heart/week",
	    "before=0,11,0,0,8,0,0 today=0,0,0,0,0,0,6 bottom=50 middle=60 top=70 full=20 "
	    "resting=56 day0=4 day1=5 day2=6 day3=0 day4=1 day5=2 day6=3 state=3",
	    __LINE__);

	/* Another quarter, another zone and another day are */
	time_is(MIDNIGHT + 7 * HOUR + 15 * MINUTE, ZONE);
	CHECK_EQ(s_history.asks, asks + 3);
	time_is(MIDNIGHT + 7 * HOUR + 16 * MINUTE, ZONE + 60);
	CHECK_EQ(s_history.asks, asks + 4);
	day = (struct dc_health_hr_day){ .day = DATE + 1, .resting = { 0, 56 } };
	time_is(MIDNIGHT + DAY, ZONE);
	day_is(&day);
	has("heart/hours",
	    "from=" NONE " to=" NONE " bottom=50 middle=100 top=150 full=100 low=0 high=0 range=0 "
	    "state=1",
	    __LINE__);
	has("heart/week",
	    "before=0,0,0,0,0,6,0 today=0,0,0,0,0,0,0 bottom=50 middle=60 top=70 full=20 "
	    "resting=0 day0=5 day1=6 day2=0 day3=1 day4=2 day5=3 day6=4 state=2",
	    __LINE__);

	/* A whole day is more than one answer */
	s_history.count = 0;
	for (uint32_t i = 0; i < 96; i++)
		measured(MIDNIGHT + i * 900, (uint8_t)(60 + i / 4), (uint8_t)(61 + i / 4));
	asks = s_history.asks;
	time_is(MIDNIGHT + DAY - MINUTE, ZONE);
	CHECK(s_history.asks > asks + 1);
	has("heart/hours",
	    "from=10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31,32,33 "
	    "to=11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31,32,33,34 bottom=50 "
	    "middle=70 top=90 full=40 low=60 high=84 range=1 state=2",
	    __LINE__);

	/* Gone: nothing is asked for any more */
	sensor(DC_HR_IDLE);
	leaves(__LINE__);
	asks = s_history.asks;
	time_is(MIDNIGHT + DAY + HOUR, ZONE);
	day_is(&day);
	CHECK_EQ(s_history.asks, asks);
}

/* ------------------------------------------------------------ the page */

/* Neither it nor what it is in is hidden */
static bool shown(const lv_obj_t *obj, const lv_obj_t *page)
{
	while (obj && obj != page && !lv_obj_is_hidden(obj))
		obj = lv_obj_get_parent(obj);
	return obj == page;
}

/* Those of the names that are there are these, in order, a blank after each */
static void there(lv_obj_t *page, const char *const *names, size_t count, const char *want,
		  unsigned int line)
{
	char text[160] = "";

	for (size_t i = 0; i < count; i++) {
		lv_obj_t *obj = part(page, names[i]);

		if (obj && shown(obj, page)) {
			strncat(text, names[i], sizeof(text) - strlen(text) - 1);
			strncat(text, " ", sizeof(text) - strlen(text) - 1);
		}
	}
	if (strcmp(text, want)) {
		printf("  FAIL %s:%u: there is %s\n  and not %s\n", __FILE__, line, text, want);
		test_failures++;
	}
}

static void now_has(lv_obj_t *page, const char *want, unsigned int line)
{
	static const char *const names[] = { "rate",	"nothing", "age", "just",
					     "earlier", "state",   "hint" };

	there(page, names, DC_ARRAY_SIZE(names), want, line);
}

static void charts(lv_obj_t *page, const char *want, unsigned int line)
{
	static const char *const names[] = { "range",	    "single",	 "none",      "hours_chart",
					     "hours_unset", "resting",	 "not_today", "week_chart",
					     "few",	    "week_unset" };

	there(page, names, DC_ARRAY_SIZE(names), want, line);
}

static void says(lv_obj_t *page, const char *name, const char *text, unsigned int line)
{
	lv_obj_t *label = part(page, name);

	if (label && strcmp(lv_label_get_text(label), text)) {
		printf("  FAIL %s:%u: %s says \"%s\"\n", __FILE__, line, name,
		       lv_label_get_text(label));
		test_failures++;
	}
}

static uint32_t color_of(lv_obj_t *page, const char *name)
{
	return lv_color_to_u32(lv_obj_get_style_text_color(part(page, name), LV_PART_MAIN)) &
	       0xffffff;
}

/* No text is cut: as wide as it is, inside the page */
static void fits(lv_obj_t *page, const char *name, unsigned int line)
{
	lv_obj_t *label = part(page, name);
	lv_area_t at, host;
	lv_point_t size;

	if (!label)
		return;
	lv_obj_update_layout(page);
	lv_obj_get_coords(label, &at);
	lv_obj_get_coords(page, &host);
	lv_text_get_size(&size, lv_label_get_text(label),
			 lv_obj_get_style_text_font(label, LV_PART_MAIN), 0, 0, LV_COORD_MAX,
			 LV_TEXT_FLAG_NONE);
	if (size.x > lv_area_get_width(&at) || at.x1 < host.x1 || at.x2 > host.x2) {
		printf("  FAIL %s:%u: %s is %d px wide in %d\n", __FILE__, line, name, (int)size.x,
		       (int)lv_area_get_width(&at));
		test_failures++;
	}
}

static void fit(lv_obj_t *page, unsigned int line)
{
	static const char *const names[] = { "day0", "day1", "day2", "day3",	 "day4",
					     "day5", "day6", "few",  "not_today" };

	for (size_t i = 0; i < DC_ARRAY_SIZE(names); i++)
		fits(page, names[i], line);
}

static void states(lv_obj_t *page)
{
	struct dc_health_hr_day day = { .day = DATE };
	lv_area_t hint, now;

	/* What is old is grey and has its age; what is of now is white and has none */
	s_history.status = DC_OK;
	s_history.count = 0;
	time_is(MIDNIGHT + 9 * HOUR, ZONE);
	day_is(&day);
	rate_is(72, MIDNIGHT + 9 * HOUR - 3 * MINUTE);
	now_has(page, "rate age ", __LINE__);
	says(page, "rate", "72", __LINE__);
	says(page, "age", "3 minutes ago", __LINE__);
	CHECK_EQ(color_of(page, "rate"), 0x8e8e93);
	sensor(DC_HR_SEARCHING);
	now_has(page, "rate age state hint ", __LINE__);
	says(page, "state", "Measuring…", __LINE__);
	says(page, "hint", "Keep your arm still", __LINE__);
	/* The third line under the rate still has room above the next part */
	fits(page, "hint", __LINE__);
	lv_obj_get_coords(part(page, "hint"), &hint);
	lv_obj_get_coords(part(page, "now"), &now);
	CHECK(hint.y2 <= now.y2);
	sensor(DC_HR_NOT_WORN);
	now_has(page, "rate age state ", __LINE__);
	says(page, "state", "Put your watch on", __LINE__);
	sensor(DC_HR_FAILED);
	says(page, "state", "Couldn’t measure", __LINE__);
	CHECK_EQ(color_of(page, "rate"), 0x8e8e93);
	rate_is(68, MIDNIGHT + 9 * HOUR);
	sensor(DC_HR_LIVE);
	now_has(page, "rate state ", __LINE__);
	says(page, "rate", "68", __LINE__);
	says(page, "state", "Current", __LINE__);
	CHECK_EQ(color_of(page, "rate"), 0xffffff);
	sensor(DC_HR_IDLE);
	now_has(page, "rate just ", __LINE__);
	CHECK_EQ(color_of(page, "rate"), 0x8e8e93);
	rate_is(68, 0);
	now_has(page, "rate earlier ", __LINE__);

	/* The charts in each of their states */
	charts(page, "none hours_chart few ", __LINE__);
	fit(page, __LINE__);
	measured(MIDNIGHT + 7 * HOUR, 72, 72);
	day.low = day.high = 72;
	day.resting[3] = 58;
	day_is(&day);
	charts(page, "single hours_chart not_today week_chart ", __LINE__);
	says(page, "single", "72", __LINE__);
	measured(MIDNIGHT + 8 * HOUR, 58, 124);
	day.low = 58;
	day.high = 124;
	day.resting[0] = 56;
	day_is(&day);
	charts(page, "range hours_chart resting week_chart ", __LINE__);
	says(page, "range", "58–124", __LINE__);
	says(page, "resting", "56", __LINE__);
	says(page, "h18", "18:00", __LINE__);
	says(page, "day0", "Thu", __LINE__);
	says(page, "day6", "Wed", __LINE__);
	fit(page, __LINE__);
	locale("en", 1);
	says(page, "h18", "6 PM", __LINE__);
	locale("zh", 1);
	says(page, "h0", "午夜", __LINE__);
	says(page, "h18", "下午6时", __LINE__);
	says(page, "day0", "周四", __LINE__);
	says(page, "day6", "今天", __LINE__);
	says(page, "unit", "次/分", __LINE__);
	sensor(DC_HR_SEARCHING);
	says(page, "state", "正在测量…", __LINE__);
	fit(page, __LINE__);
	locale("en", 0);
	sensor(DC_HR_IDLE);

	/* Nobody has set the clock */
	s_history.status = DC_ENODATA;
	day = (struct dc_health_hr_day){ 0 };
	time_is(600, 0);
	day_is(&day);
	charts(page, "hours_unset week_unset ", __LINE__);
	s_history.status = DC_OK;
}

/* A launch from the launcher: the pictures of it are of the page before the surface is entered.
 * What it shows is today's by then, and nothing is followed or measured for it yet */
static void launched(void)
{
	const struct dc_health_hr_day day = {
		.day = DATE, .low = 58, .high = 124, .resting = { 56 }
	};
	unsigned int before = followers(), asks = s_live.asks;
	nav_token_t token;
	lv_obj_t *page;
	int rc = 0;

	s_history.count = 0;
	measured(MIDNIGHT + 9 * HOUR, 58, 124);
	time_is(MIDNIGHT + 10 * HOUR, ZONE);
	day_is(&day);
	rate_is(66, MIDNIGHT + 8 * HOUR);
	token = nav_predict(heart_desc.name);
	CHECK(token != 0);
	CHECK_EQ(followers(), before);
	for (int i = 0; token && rc == 0 && i < 400; i++) {
		run_for(5);
		rc = nav_continue(token);
	}
	CHECK_EQ(rc, 1);
	page = nav_host(token);
	if (page) {
		now_has(page, "rate age ", __LINE__);
		says(page, "age", "2 hours ago", __LINE__);
		charts(page, "range hours_chart resting week_chart ", __LINE__);
	}
	/* The finger went on: it was never entered, and there is nothing to leave */
	nav_cancel(token);
	run_for(50);
	CHECK_EQ(followers(), before);
	CHECK_EQ(s_live.asks, asks);
}

/* Its three parts under the crown, in the measures of the steps' page (test_steps.c) */
static void moves(struct pm_page *base)
{
	lv_obj_t *page = pm_page_host(base), *pages = part(page, "pages");
	const int turns[] = { 7, 7, 1, -20 };
	const int32_t to[] = { PART, 2 * PART, END, 0 };

	CHECK_EQ(lv_obj_get_y(part(page, "hours")), PART);
	CHECK_EQ(lv_obj_get_y(part(page, "week")), END);
	for (size_t i = 0; i < DC_ARRAY_SIZE(turns); i++) {
		const struct wm_input ev = { .kind = WM_INPUT_CROWN_TURN,
					     .steps = turns[i],
					     .phases = turns[i] * WM_CROWN_DETENT };

		CHECK(pm_page_turn(base, &ev));
		run_for(900);
		CHECK_EQ(lv_obj_get_scroll_y(pages), to[i]);
	}
	test_plays_forget();
}

void test_heart(void)
{
	lv_mem_monitor_t before = { 0 }, after = { 0 };
	unsigned int follow;

	CHECK_EQ(dc_query_provide(&dc_health_hr_history, on_history, NULL), DC_OK);
	CHECK_EQ(dc_command_handle(&dc_health_hr_live, gui_dc_exec(), on_live, NULL), DC_OK);
	locale("en", 0);
	screen(DC_SCREEN_ON);
	/* Whatever other tests have left on */
	wm_display_watch(false);
	measures();
	now();
	history();
	launched();

	follow = followers();
	for (int round = 0; round < 4; round++) {
		struct pm_page *base = pm_page_build(&heart_desc, "root");

		CHECK(base != NULL);
		if (base == NULL)
			return;
		pm_page_show(base);
		run_for(50);
		if (round == 0) {
			enters(__LINE__);
			states(pm_page_host(base));
			moves(base);
			leaves(__LINE__);
		}
		pm_page_drop(base);
		run_for(200);
		/* Nothing of it is left */
		CHECK_EQ(followers(), follow);
		lv_mem_monitor(round < 3 ? &before : &after);
	}
	/* By the pieces: the heap may cut the same ones a few bytes differently */
	CHECK_EQ(after.used_cnt, before.used_cnt);
}
