// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * wm tests: a time of day and a moment with its day as text (wm/text/moment.h), in each language
 * and with either clock, from the system's packs.
 */
#include "harness.h"

#include "datacenter/datacenter.h"
#include "datacenter/topics/quiet.h"
#include "datacenter/topics/settings.h"
#include "text/moment.h"

#include <string.h>

static void locale(const char *language, bool hour12)
{
	struct dc_settings_locale l = { .hour12 = hour12 };

	lv_snprintf(l.language, sizeof(l.language), "%s", language);
	CHECK_EQ(dc_publish(&dc_settings_locale, &l, sizeof(l)), DC_OK);
	run_for(20);
}

/* For a console that has to be ASCII */
static void show(const char *s)
{
	for (; *s != '\0'; s++)
		printf(*s >= ' ' && *s <= '~' ? "%c" : "\\x%02X", (unsigned char)*s);
}

static void is(const char *got, const char *want, unsigned int line)
{
	if (strcmp(got, want) == 0)
		return;
	printf("  FAIL %s:%u: \"", __FILE__, line);
	show(got);
	printf("\" is not \"");
	show(want);
	printf("\"\n");
	test_failures++;
}

/* The first and last minute, and those around each change of the hour's name */
static void check_time(void)
{
	static const struct {
		uint16_t minute;
		const char *h24, *en12, *zh12;
	} times[] = {
		{ 0, "0:00", "12:00 AM", "上午12:00" },
		{ 59, "0:59", "12:59 AM", "上午12:59" },
		{ 60, "1:00", "1:00 AM", "上午1:00" },
		{ 425, "7:05", "7:05 AM", "上午7:05" },
		{ 719, "11:59", "11:59 AM", "上午11:59" },
		{ 720, "12:00", "12:00 PM", "下午12:00" },
		{ 780, "13:00", "1:00 PM", "下午1:00" },
		{ 1320, "22:00", "10:00 PM", "下午10:00" },
		{ 1439, "23:59", "11:59 PM", "下午11:59" },
	};
	char text[MOMENT_TIME_MAX];

	for (size_t i = 0; i < DC_ARRAY_SIZE(times); i++) {
		locale("en", false);
		CHECK_EQ(moment_time(times[i].minute, text, sizeof(text)), strlen(times[i].h24));
		is(text, times[i].h24, __LINE__);
		locale("en", true);
		(void)moment_time(times[i].minute, text, sizeof(text));
		is(text, times[i].en12, __LINE__);
		locale("zh", true);
		(void)moment_time(times[i].minute, text, sizeof(text));
		is(text, times[i].zh12, __LINE__);
		locale("zh", false);
		(void)moment_time(times[i].minute, text, sizeof(text));
		is(text, times[i].h24, __LINE__);
	}
	/* Cut at the end of the buffer, and terminated there */
	CHECK_EQ(moment_time(1320, text, 4), 3);
	is(text, "22:", __LINE__);
}

static void check_moment(void)
{
	static const struct {
		const char *key;
		uint8_t day;
		uint16_t minute;
		const char *en, *zh;
	} moments[] = {
		{ "quiet.until", DC_QUIET_NEVER, 0, "Until you turn it off", "直到你关闭" },
		{ "quiet.until", DC_QUIET_TODAY, 540, "Until 9:00 today", "到今天 9:00" },
		{ "quiet.until", DC_QUIET_TODAY, 719, "Until 11:59 today", "到今天 11:59" },
		{ "quiet.until", DC_QUIET_TODAY, 720, "Until 12:00", "到 12:00" },
		{ "quiet.until", DC_QUIET_TODAY, 900, "Until 15:00", "到 15:00" },
		{ "quiet.until", DC_QUIET_TOMORROW, 420, "Until 7:00 tomorrow", "到明天 7:00" },
		{ "quiet.until", DC_QUIET_AFTER, 420, "Until 7:00 in 2 days", "到后天 7:00" },
		{ "quiet.from", DC_QUIET_NEVER, 0, "Off", "未开启" },
		/* A family without a word for the morning has the day's for it */
		{ "quiet.from", DC_QUIET_TODAY, 0, "Turns on at 0:00", "0:00 开启" },
		{ "quiet.from", DC_QUIET_TODAY, 1320, "Turns on at 22:00", "22:00 开启" },
		{ "quiet.from", DC_QUIET_TOMORROW, 1320, "Turns on tomorrow at 22:00",
		  "明天 22:00 开启" },
		{ "quiet.from", DC_QUIET_AFTER, 120, "Turns on in 2 days at 2:00",
		  "后天 2:00 开启" },
		/* What no pack has is seen */
		{ "no.such", DC_QUIET_TODAY, 60, "no.such.today", "no.such.today" },
	};
	char text[MOMENT_TEXT_MAX];

	for (size_t i = 0; i < DC_ARRAY_SIZE(moments); i++) {
		locale("en", false);
		CHECK_EQ(moment_text(moments[i].key, moments[i].day, moments[i].minute, text,
				     sizeof(text)),
			 strlen(moments[i].en));
		is(text, moments[i].en, __LINE__);
		locale("zh", false);
		(void)moment_text(moments[i].key, moments[i].day, moments[i].minute, text,
				  sizeof(text));
		is(text, moments[i].zh, __LINE__);
	}
	locale("en", true);
	(void)moment_text("quiet.until", DC_QUIET_TOMORROW, 1320, text, sizeof(text));
	is(text, "Until 10:00 PM tomorrow", __LINE__);
	locale("zh", true);
	(void)moment_text("quiet.from", DC_QUIET_TODAY, 1320, text, sizeof(text));
	is(text, "下午10:00 开启", __LINE__);
	(void)moment_text("quiet.from", DC_QUIET_TOMORROW, 1320, text, sizeof(text));
	is(text, "明天下午10:00 开启", __LINE__);
}

void test_moment(void)
{
	check_time();
	check_moment();
	publish_language("en");
	run_for(20);
}
