// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Stories nobody thought of. Each word is chosen from what the watch says at that moment, so that
 * time often stops a minute before, at or after one at which something changes, and nights begin
 * and end near now. A failure prints the story: replay() tells it again.
 */
#include "replay.h"

#include "time/civil.h"
#include "time/zones.h"

#include <stdio.h>
#include <string.h>

/* The same stories every time; another number, others */
#define SEED	0x6a616e75U
#define STORIES 4000
#define WORDS	12

static uint32_t seed = SEED;

/* 0 to n - 1 (xorshift32) */
static uint32_t rnd(uint32_t n)
{
	seed ^= seed << 13;
	seed ^= seed >> 17;
	seed ^= seed << 5;
	return seed % n;
}

static int64_t around(int64_t near, uint32_t by)
{
	return near + (int64_t)rnd(2 * by + 1) - by;
}

/* A beginning: any day of twelve years, or the evening before or the day of a change of offset */
static void begin(struct watch *w, char *word)
{
	/* The Sundays on which London changes in 2026 to 2028, at 1:00 UTC */
	static const uint32_t changes[] = { 1774746000, 1792890000, 1806195600,
					    1824944400, 1837645200, 1856394000 };

	if (rnd(16) == 0)
		snprintf(word, WORD_MAX, "unset");
	else if (rnd(2) == 0)
		replay_time(w, "at=", around(changes[rnd(6)], 1500) / 60 * 60 + rnd(24) * 3600,
			    word);
	else
		replay_time(w, "at=", 1704067200 + (int64_t)rnd(12 * 365 * 1440) * 60, word);
}

/* A minute of the day: any, a round one, one near now, or one the changes of London touch */
static unsigned int minute_of_day(const struct watch *w)
{
	switch (rnd(4)) {
	case 0:
		return rnd(1440);
	case 1:
		return rnd(48) * 30;
	case 2:
		return (unsigned int)(around(w->clock_s / 60, 3) % 1440 + 1440) % 1440;
	default:
		return rnd(13) * 15;
	}
}

static void go_on(const struct watch *w, char *word)
{
	struct dc_quiet_now now;
	int64_t minutes = rnd(1000);

	replay_now(w, &now);
	/* Up to about the moment that is shown, in most cases */
	if (now.day != DC_QUIET_NEVER && rnd(4) != 0) {
		const struct dc_quiet_now before = now;
		struct dc_time_clock c;
		int16_t offset = 0;

		(void)time_zone_offset(w->zone, w->clock_s, &offset);
		time_civil(w->clock_s, offset, &c);
		minutes = (before.minute - (c.hour * 60 + c.minute) + 1440) % 1440;
		if (minutes > 2)
			minutes += (int64_t)rnd(3) - 2;
		else
			minutes = rnd(4);
	}
	/* Each minute costs time to compute: long ways are slept through */
	snprintf(word, WORD_MAX, minutes <= 90 && rnd(3) != 0 ? "wait=%d" : "restart=%d",
		 (int)minutes);
}

static void clock_or_zone(const struct watch *w, char *word)
{
	static const char *const zones[] = { "Europe/London", "Europe/London", "UTC+08:00",
					     "UTC-05:00",     "UTC+05:45",     "UTC+14:00",
					     "UTC-12:00" };

	switch (rnd(8)) {
	case 0:
	case 1:
		snprintf(word, WORD_MAX, "zone=%s", zones[rnd(7)]);
		break;
	case 2:
		snprintf(word, WORD_MAX, "adjust=%d", (int)around(0, 200));
		break;
	case 3:
		replay_time(w, "rtc=", around(w->clock_s, 200000), word);
		break;
	case 4:
		snprintf(word, WORD_MAX, "lost=%d", (int)rnd(100));
		break;
	default:
		replay_time(w, "set=", around(w->clock_s, rnd(2) ? 6000 : 100000), word);
	}
}

static void next_word(const struct watch *w, char *word)
{
	static const char *const choices[] = { "hour", "morning", "good", "period" };
	const struct quiet_time t = { (uint32_t)w->clock_s, w->zone, w->set };
	struct dc_quiet_choices c;
	struct dc_quiet_now now;
	unsigned int from, to;

	replay_now(w, &now);
	switch (rnd(12)) {
	case 0:
	case 1:
	case 2:
	case 3:
		go_on(w, word);
		break;
	case 4:
		clock_or_zone(w, word);
		break;
	case 5:
	case 6:
		snprintf(word, WORD_MAX,
			 w->period.automatic && rnd(3) == 0 ? "daily=off" : "daily=on");
		break;
	case 7:
	case 8:
		from = minute_of_day(w);
		do {
			to = rnd(2) ? minute_of_day(w) : (from + 1 + rnd(20)) % 1440;
		} while (to == from);
		snprintf(word, WORD_MAX, "daily=%u:%02u-%u:%02u", from / 60, from % 60, to / 60,
			 to % 60);
		break;
	default:
		if (now.on && rnd(3) != 0) {
			snprintf(word, WORD_MAX, "off");
			break;
		}
		quiet_choices(&w->state, &w->period, &t, &c);
		from = rnd(c.count);
		snprintf(word, WORD_MAX, "%s%s", c.list[from].can ? "" : "!",
			 choices[c.list[from].choice - DC_QUIET_SET_HOUR]);
	}
}

void test_random(void)
{
	static char story[STORY_MAX];
	static struct watch w;
	char word[WORD_MAX];
	unsigned int words = 0;
	int64_t days = 0;

	for (int i = 0; i < STORIES && test_failures < 5; i++) {
		int64_t before;
		size_t n;

		memset(&w, 0, sizeof(w));
		/* The interpreter begins in this zone as well */
		(void)replay_word(&w, "zone=Europe/London");
		begin(&w, word);
		n = (size_t)snprintf(story, sizeof(story), "%s", word);
		for (int k = 0; k < WORDS; k++, words++) {
			before = w.clock_s;
			if (!replay_word(&w, word)) {
				printf("  FAIL story %d\n    at %s: %s\n    %s\n", i, word, w.why,
				       story);
				test_failures++;
				break;
			}
			if (strncmp(word, "wait", 4) == 0 || strncmp(word, "restart", 7) == 0)
				days += w.clock_s - before;
			next_word(&w, word);
			n += (size_t)snprintf(story + n, sizeof(story) - n, " %s", word);
		}
	}
	printf("random: seed 0x%x, %u words, %u days\n", SEED, words, (unsigned int)(days / 86400));
}
