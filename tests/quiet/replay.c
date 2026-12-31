// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * A story, word by word, as the service would live it.
 */
#include "replay.h"

#include "time/civil.h"
#include "time/zones.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *const names[] = {
	[DC_QUIET_SET_OFF] = "off",	    [DC_QUIET_SET_HOUR] = "hour",
	[DC_QUIET_SET_MORNING] = "morning", [DC_QUIET_SET_ON] = "good",
	[DC_QUIET_SET_PERIOD] = "period",
};

static struct quiet_time now_of(const struct watch *w)
{
	return (struct quiet_time){
		.epoch = (uint32_t)(w->clock_s - w->clock_s % 60),
		.zone = w->zone,
		.set = w->set,
	};
}

void replay_now(const struct watch *w, struct dc_quiet_now *now)
{
	const struct quiet_time t = now_of(w);

	quiet_look(&w->state, &w->period, &t, now);
}

static void moment_word(uint8_t day, uint16_t minute, char *out, size_t size)
{
	if (day == DC_QUIET_NEVER)
		snprintf(out, size, "never");
	else
		snprintf(out, size, "%u:%02u%s", minute / 60U, minute % 60U,
			 day == DC_QUIET_TODAY	  ? "" :
			 day == DC_QUIET_TOMORROW ? "+1" :
						    "+2");
}

static void now_word(const struct dc_quiet_now *now, char *out, size_t size)
{
	char when[16];

	moment_word(now->day, now->minute, when, sizeof(when));
	if (now->look == DC_QUIET_OFF && now->day == DC_QUIET_NEVER)
		snprintf(out, size, "=off");
	else
		snprintf(out, size, "=%s,%s",
			 now->look == DC_QUIET_ON    ? "on" :
			 now->look == DC_QUIET_LATER ? "later" :
						       "off",
			 when);
}

/* The rules and the oracle at this minute. The structs are equal to the last byte, padding too */
static bool agree(struct watch *w)
{
	const struct quiet_time t = now_of(w);
	struct dc_quiet_choices rules, oracle;
	struct dc_quiet_now now, wanted;
	char a[24], b[24];

	quiet_look(&w->state, &w->period, &t, &now);
	oracle_look(&w->oracle, &wanted);
	now_word(&now, a, sizeof(a));
	now_word(&wanted, b, sizeof(b));
	if (memcmp(&now, &wanted, sizeof(now)) != 0) {
		snprintf(w->why, sizeof(w->why), "the rules say %s (on %u), the oracle %s (on %u)",
			 a, now.on, b, wanted.on);
		return false;
	}
	quiet_choices(&w->state, &w->period, &t, &rules);
	oracle_choices(&w->oracle, &oracle);
	if (rules.count != oracle.count) {
		snprintf(w->why, sizeof(w->why), "the rules have %u choices, the oracle %u",
			 rules.count, oracle.count);
		return false;
	}
	for (uint8_t i = 0; i < rules.count; i++) {
		if (memcmp(&rules.list[i], &oracle.list[i], sizeof(rules.list[i])) == 0)
			continue;
		moment_word(rules.list[i].end.day, rules.list[i].end.minute, a, sizeof(a));
		moment_word(oracle.list[i].end.day, oracle.list[i].end.minute, b, sizeof(b));
		snprintf(w->why, sizeof(w->why),
			 "choice %u: the rules say %s until %s (%u, can %u), the oracle %s "
			 "until %s (%u, can %u)",
			 i, names[rules.list[i].choice], a, rules.list[i].end.epoch,
			 rules.list[i].can, names[oracle.list[i].choice], b,
			 oracle.list[i].end.epoch, oracle.list[i].can);
		return false;
	}
	return true;
}

static void tidy(struct watch *w)
{
	const struct quiet_time t = now_of(w);

	quiet_tidy(&w->state, &w->period, &t);
}

/* The minutes from one to the next full one, each looked at */
static bool wait(struct watch *w, long minutes)
{
	struct dc_quiet_now now;

	for (long i = 0; i < minutes; i++) {
		const int64_t next = w->clock_s - w->clock_s % 60 + 60;

		oracle_wait(&w->oracle, next - w->clock_s);
		w->clock_s = next;
		tidy(w);
		replay_now(w, &now);
		if (now.on != oracle_on(&w->oracle)) {
			snprintf(w->why, sizeof(w->why), "after %ld minutes it is %s", i + 1,
				 now.on ? "on" : "off");
			return false;
		}
	}
	return true;
}

static void stored(struct watch *w)
{
	const struct quiet_time t = now_of(w);

	quiet_stored(&w->state, &t);
	quiet_tidy(&w->state, &w->period, &t);
}

static bool read_time(const struct watch *w, const char *s, int64_t *clock_s)
{
	int year, month, day, hour, minute, second = 0;

	return sscanf(s, "%d-%d-%dT%d:%d:%d", &year, &month, &day, &hour, &minute, &second) >= 5 &&
	       time_zone_utc(w->zone,
			     (time_days_from_civil(year, month, day) * 1440 + hour * 60 + minute) *
					     60 +
				     second,
			     clock_s) == 0;
}

void replay_time(const struct watch *w, const char *before, int64_t clock_s, char *word)
{
	struct dc_time_clock c;
	int16_t offset = 0;

	(void)time_zone_offset(w->zone, clock_s, &offset);
	time_civil(clock_s, offset, &c);
	snprintf(word, WORD_MAX, "%s%04u-%02u-%02uT%02u:%02u:%02u", before, c.year, c.month, c.day,
		 c.hour, c.minute, (unsigned int)(clock_s % 60));
}

static const char *zone_named(const char *name)
{
	static char zones[8][32];
	size_t i = 0;

	while (zones[i][0] != '\0' && strcmp(zones[i], name) != 0)
		if (++i == DC_ARRAY_SIZE(zones))
			return zones[0];
	snprintf(zones[i], sizeof(zones[i]), "%s", name);
	return zones[i];
}

static void begin(struct watch *w, int64_t clock_s, bool set)
{
	w->clock_s = clock_s;
	w->set = set;
	w->period = (struct dc_settings_quiet){ .from_min = 22 * 60, .to_min = 7 * 60 };
	memset(&w->state, 0, sizeof(w->state));
	memset(&w->oracle, 0, sizeof(w->oracle));
	w->oracle.period = w->period;
	w->oracle.zone = w->zone;
	w->oracle.clock_s = clock_s;
	w->oracle.set = set;
}

static void set_clock(struct watch *w, int64_t clock_s)
{
	quiet_clock_set(&w->state, clock_s - w->clock_s);
	w->clock_s = clock_s;
	w->set = true;
	tidy(w);
	oracle_set(&w->oracle, clock_s);
}

static bool daily(struct watch *w, const char *s)
{
	const struct quiet_time t = now_of(w);
	struct dc_settings_quiet p = w->period;
	unsigned int from_h, from_m, to_h, to_m;

	if (strcmp(s, "on") == 0 || strcmp(s, "off") == 0) {
		p.automatic = s[1] == 'n';
	} else {
		if (sscanf(s, "%u:%u-%u:%u", &from_h, &from_m, &to_h, &to_m) != 4)
			return false;
		p.from_min = (uint16_t)(from_h * 60 + from_m);
		p.to_min = (uint16_t)(to_h * 60 + to_m);
	}
	quiet_settings(&w->state, &w->period, &p, &t);
	w->period = p;
	tidy(w);
	oracle_period(&w->oracle, &p);
	return true;
}

static bool choose(struct watch *w, const char *word)
{
	const struct quiet_time t = now_of(w);
	const bool wanted = word[0] != '!';
	const struct quiet_state before = w->state;
	uint8_t choice;
	bool ok;

	word += !wanted;
	for (choice = 0; choice < DC_ARRAY_SIZE(names); choice++)
		if (strcmp(names[choice], word) == 0)
			break;
	ok = quiet_choose(&w->state, choice, &w->period, &t);
	if (choice == DC_ARRAY_SIZE(names) || ok != wanted ||
	    oracle_choose(&w->oracle, choice) != ok ||
	    (!ok && memcmp(&before, &w->state, sizeof(before)) != 0)) {
		snprintf(w->why, sizeof(w->why), "it was %s", ok ? "taken" : "refused");
		return false;
	}
	tidy(w);
	return true;
}

static bool expect_now(struct watch *w, const char *word)
{
	struct dc_quiet_now now;
	char is[24];

	replay_now(w, &now);
	now_word(&now, is, sizeof(is));
	if (strcmp(is, word) != 0)
		snprintf(w->why, sizeof(w->why), "it is %s", is);
	return w->why[0] == '\0';
}

static bool expect_choice(struct watch *w, const char *word)
{
	const struct quiet_time t = now_of(w);
	const bool wanted = word[0] != '!';
	struct dc_quiet_choices choices;
	char is[WORD_MAX], when[16];

	word += wanted ? 1 : 2;
	quiet_choices(&w->state, &w->period, &t, &choices);
	for (uint8_t i = 0; i < choices.count; i++) {
		const char *name = names[choices.list[i].choice];

		if (strncmp(name, word, strlen(name)) != 0)
			continue;
		moment_word(choices.list[i].end.day, choices.list[i].end.minute, when,
			    sizeof(when));
		snprintf(is, sizeof(is), "%s,%s", name, choices.list[i].can ? when : "no");
		if (!wanted || strcmp(is, word) != 0)
			snprintf(w->why, sizeof(w->why), "it is ?%s", is);
		return w->why[0] == '\0';
	}
	if (wanted)
		snprintf(w->why, sizeof(w->why), "there is no such choice");
	return !wanted;
}

bool replay_word(struct watch *w, const char *word)
{
	const char *arg = strchr(word, '=');
	const size_t n = arg ? (size_t)(arg - word) : 0;
	int64_t clock_s;
	bool ok = true;

	w->why[0] = '\0';
	if (word[0] == '=')
		return expect_now(w, word);
	if (word[0] == '?' || (word[0] == '!' && word[1] == '?'))
		return expect_choice(w, word);
	if (strcmp(word, "unset") == 0) {
		/* Where the clock begins that nobody set */
		begin(w, time_days_from_civil(2000, 1, 1) * 86400, false);
	} else if (!arg) {
		ok = choose(w, word);
	} else if (strncmp(word, "zone", n) == 0) {
		w->zone = zone_named(arg + 1);
		tidy(w);
		oracle_zone(&w->oracle, w->zone);
	} else if (strncmp(word, "wait", n) == 0) {
		ok = wait(w, atol(arg + 1));
	} else if (strncmp(word, "restart", n) == 0) {
		w->clock_s += atol(arg + 1) * 60;
		/* What a clock without the time has counted meanwhile says nothing */
		if (w->set)
			oracle_wait(&w->oracle, w->clock_s - w->oracle.clock_s);
		else
			oracle_lost_clock(&w->oracle, w->clock_s);
		stored(w);
	} else if (strncmp(word, "lost", n) == 0) {
		w->clock_s = (time_days_from_civil(2000, 1, 1) * 1440 + atol(arg + 1)) * 60;
		w->set = false;
		oracle_lost_clock(&w->oracle, w->clock_s);
		stored(w);
	} else if (strncmp(word, "adjust", n) == 0) {
		set_clock(w, w->clock_s + atol(arg + 1));
	} else if (strncmp(word, "daily", n) == 0) {
		ok = daily(w, arg + 1);
	} else {
		ok = read_time(w, arg + 1, &clock_s);
		if (ok && strncmp(word, "at", n) == 0) {
			begin(w, clock_s, true);
		} else if (ok && strncmp(word, "set", n) == 0) {
			set_clock(w, clock_s);
		} else if (ok && strncmp(word, "rtc", n) == 0) {
			w->clock_s = clock_s;
			w->set = true;
			oracle_other_clock(&w->oracle, clock_s);
			stored(w);
		} else {
			ok = false;
		}
	}
	if (!ok && w->why[0] == '\0')
		snprintf(w->why, sizeof(w->why), "nobody knows this word");
	return ok && agree(w);
}

bool replay(const char *name, const char *story)
{
	static struct watch w;
	char word[WORD_MAX];
	int used;

	memset(&w, 0, sizeof(w));
	w.zone = zone_named("Europe/London");
	for (const char *s = story; sscanf(s, " %47s%n", word, &used) == 1; s += used) {
		if (replay_word(&w, word))
			continue;
		printf("  FAIL %s\n    at %s: %s\n    %s\n", name, word, w.why, story);
		test_failures++;
		return false;
	}
	return true;
}
