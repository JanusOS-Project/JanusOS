// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * When the heart rate is measured (docs/architecture/heart-rate.md): the rules of
 * services/health/measure.c by table, a second at a time, and anything at all in any order, in
 * which the light is never on without a reason.
 */
#include "harness.h"

#include "health/measure.h"

#include "datacenter/topics/health.h"

#include <string.h>

/* ---------------------------------------------------------------- by table */

enum {
	END,
	WAIT, /* so many seconds of which each brings one of the sensor's, if its light is on */
	FACT, /* a fact, from now on */
	FACT_NOT,
	WORLD, /* what the seconds and minutes from now on find: a set of the flags below */
	FAIL, /* the sensor ends by itself */
};

enum {
	BARE = 1, /* no skin */
	UNSURE = 2, /* a rate that nobody is sure of */
	MOVES = 4, /* the arm moves */
	AWAY = 8, /* the watch lies as it was left */
	UNSET = 16, /* nobody has set the clock */
	BLIND = 32, /* nothing tells how the watch lies */
};

struct op {
	uint8_t what;
	uint16_t n;
};

#define OPS	       14
#define SECONDS(count) { WAIT, (count) }
#define MINUTES(count) { WAIT, (count) * 60 }
#define IS(fact)       { FACT, MEASURE_##fact }
#define NOT(fact)      { FACT_NOT, MEASURE_##fact }
#define FIND(flags)    { WORLD, (flags) }
#define FAILS	       { FAIL, 0 }

/* A period of ten minutes, and a time/clock at each full minute after the start */
#define PERIOD_MS 600000u

struct scene {
	const char *name;
	/*
	 * Each change of the light as "+<second>" or "-<second>", with the state in between if that
	 * is another one, by its first letter: Searching, Live, Not worn, Failed, Idle
	 */
	const char *seen;
	struct op ops[OPS];
};

#define SCENE(title, changes, ...)                                         \
	{                                                                  \
		.name = (title), .seen = (changes), .ops = { __VA_ARGS__ } \
	}

static const struct scene scenes[] = {
	SCENE("the setting is off", "", NOT(ON), MINUTES(60)),

	/* The page */
	SCENE("a page on a lit screen", "+0S1L9I-9", NOT(ON), IS(LIT), IS(PAGE), SECONDS(9),
	      NOT(PAGE), SECONDS(9)),
	SCENE("a page on a dark screen", "+5S6L8I-8", NOT(ON), IS(PAGE), SECONDS(5), IS(LIT),
	      SECONDS(3), NOT(LIT), SECONDS(9)),
	SCENE("dark and lit again with the page open", "+0S1L3I-3+5S6L7I-7", NOT(ON), IS(LIT),
	      IS(PAGE), SECONDS(3), NOT(LIT), SECONDS(2), IS(LIT), SECONDS(2), NOT(PAGE)),
	SCENE("said twice", "+0S1L9I-9", NOT(ON), IS(LIT), IS(PAGE), SECONDS(4), IS(PAGE), IS(LIT),
	      SECONDS(5), NOT(PAGE), NOT(PAGE), SECONDS(9)),
	SCENE("a page on the charger, while saving, with no clock", "+0S1L9I-9", NOT(ON),
	      IS(CHARGING), IS(SAVING), FIND(UNSET), IS(LIT), IS(PAGE), SECONDS(9), NOT(PAGE)),
	SCENE("nothing sure on a page", "+0S", NOT(ON), IS(LIT), IS(PAGE), FIND(UNSURE),
	      MINUTES(20)),
	SCENE("no longer sure", "+0S1L9S11L", NOT(ON), IS(LIT), IS(PAGE), SECONDS(4), FIND(UNSURE),
	      SECONDS(6), FIND(0), SECONDS(5)),
	SCENE("not worn, and then it is", "+0S3N11L", NOT(ON), IS(LIT), IS(PAGE), FIND(BARE),
	      SECONDS(10), FIND(0), SECONDS(5)),
	SCENE("off the arm meanwhile", "+0S1L6S8N", NOT(ON), IS(LIT), IS(PAGE), SECONDS(5),
	      FIND(BARE), SECONDS(20)),
	SCENE("a second without skin", "+0S1L6S7L", NOT(ON), IS(LIT), IS(PAGE), SECONDS(5),
	      FIND(BARE), SECONDS(1), FIND(0), SECONDS(5)),

	/* A daily measurement: the first one a period after the start */
	SCENE("every ten minutes", "+600S601I-601+1200S1201I-1201+1800S1801I-1801", MINUTES(35)),
	SCENE("half a minute at most", "+600S630I-630+1200S1230I-1230", FIND(UNSURE), MINUTES(25)),
	SCENE("sure after a while", "+600S611I-611+1200S1201I-1201", FIND(UNSURE), SECONDS(610),
	      FIND(0), MINUTES(15)),
	SCENE("on the charger", "+1200S1201I-1201", IS(CHARGING), SECONDS(1150), NOT(CHARGING),
	      MINUTES(5)),
	SCENE("put on the charger", "+600S605I-605+1260S1261I-1261", FIND(UNSURE), SECONDS(605),
	      IS(CHARGING), SECONDS(600), NOT(CHARGING), FIND(0), MINUTES(5)),
	SCENE("power saving", "+1200S1201I-1201", IS(SAVING), SECONDS(1150), NOT(SAVING),
	      MINUTES(5)),
	SCENE("power saving meanwhile", "+600S605I-605", FIND(UNSURE), SECONDS(605), IS(SAVING),
	      MINUTES(30)),
	SCENE("turned off meanwhile", "+600S605I-605", FIND(UNSURE), SECONDS(605), NOT(ON),
	      MINUTES(30)),
	SCENE("turned on late", "+1200S1201I-1201", NOT(ON), SECONDS(1150), IS(ON), MINUTES(5)),
	SCENE("nobody has set the clock", "+1200S1201I-1201", FIND(UNSET), SECONDS(1150), FIND(0),
	      MINUTES(5)),

	/* An arm that moves: five minutes, and then all the same */
	SCENE("the arm moves for two minutes", "+720S721I-721", FIND(MOVES), SECONDS(710), FIND(0),
	      MINUTES(9)),
	SCENE("the arm moves all the time", "+900S901I-901+1800S1801I-1801", FIND(MOVES),
	      MINUTES(32)),
	SCENE("movement counts from when it could begin", "+1500S1501I-1501", FIND(MOVES),
	      IS(CHARGING), SECONDS(1150), NOT(CHARGING), MINUTES(8)),

	/* Off the arm: three seconds of light, and none until somebody takes it up */
	SCENE("on a table", "+600S603I-603", FIND(BARE | AWAY), MINUTES(600)),
	SCENE("on a table that is bumped", "+600S603I-603+1260S1263I-1263", FIND(BARE | AWAY),
	      SECONDS(1210), FIND(BARE), SECONDS(100), FIND(BARE | AWAY), MINUTES(600)),
	SCENE("put on again", "+600S603I-603+1260S1261I-1261", FIND(BARE | AWAY), SECONDS(1250),
	      FIND(0), MINUTES(8)),
	SCENE("a page finds it on a table", "+0S3N10I-10", IS(LIT), IS(PAGE), FIND(BARE | AWAY),
	      SECONDS(10), NOT(PAGE), MINUTES(600)),
	SCENE("a lit screen on a table", "+600S603I-603", FIND(BARE | AWAY), SECONDS(1210), IS(LIT),
	      SECONDS(5), NOT(LIT), MINUTES(600)),

	/* The same with no accelerometer: until somebody uses it */
	SCENE("blind: a night on a table", "+600S603I-603", FIND(BARE | BLIND), MINUTES(600)),
	SCENE("blind: taken up and used", "+600S603I-603+7260S7261I-7261", FIND(BARE | BLIND),
	      SECONDS(7210), IS(LIT), SECONDS(5), NOT(LIT), FIND(BLIND), MINUTES(8)),
	SCENE("blind: used before it is due", "+600S603I-603+1200S1201I-1201", FIND(BARE | BLIND),
	      SECONDS(700), IS(LIT), SECONDS(5), NOT(LIT), FIND(BLIND), MINUTES(10)),
	SCENE("blind: used and put back", "+600S603I-603+1260S1263I-1263", FIND(BARE | BLIND),
	      SECONDS(1210), IS(LIT), SECONDS(5), NOT(LIT), MINUTES(600)),
	SCENE("blind: the charger comes and goes", "+600S603I-603+1860S1861I-1861",
	      FIND(BARE | BLIND), SECONDS(1210), IS(CHARGING), SECONDS(600), NOT(CHARGING),
	      FIND(BLIND), MINUTES(5)),
	SCENE("blind: the charger goes", "+0S3N10I-10+1260S1261I-1261", IS(CHARGING), IS(LIT),
	      IS(PAGE), FIND(BARE | BLIND), SECONDS(10), NOT(PAGE), NOT(LIT), SECONDS(1200),
	      NOT(CHARGING), FIND(BLIND), MINUTES(5)),
	SCENE("blind: what was so before is nobody's hand", "+600S603I-603", IS(LIT),
	      FIND(BARE | BLIND), SECONDS(700), IS(LIT), NOT(CHARGING), SECONDS(600), NOT(LIT),
	      NOT(CHARGING), MINUTES(600)),
	SCENE("blind: a page finds it on a table", "+0S3N10I-10", IS(LIT), IS(PAGE),
	      FIND(BARE | BLIND), SECONDS(10), NOT(PAGE), NOT(LIT), MINUTES(600)),

	/* Both */
	SCENE("the page has a reading: a period from there", "+300S301L310I-310+900S901I-901",
	      SECONDS(300), IS(LIT), IS(PAGE), SECONDS(10), NOT(PAGE), MINUTES(12)),
	SCENE("the page opens in a daily one", "+600S611L620I-620", FIND(UNSURE), SECONDS(605),
	      IS(LIT), IS(PAGE), SECONDS(5), FIND(0), SECONDS(10), NOT(PAGE), MINUTES(5)),
	SCENE("and closes in it: it goes on", "+600S621I-621", FIND(UNSURE), SECONDS(605), IS(LIT),
	      IS(PAGE), SECONDS(5), NOT(PAGE), SECONDS(10), FIND(0), MINUTES(5)),
	SCENE("and closes in it: half a minute from its own start", "+600S630I-630", FIND(UNSURE),
	      SECONDS(605), IS(LIT), IS(PAGE), SECONDS(20), NOT(PAGE), MINUTES(5)),
	SCENE("and closes after it", "+600S640I-640", FIND(UNSURE), SECONDS(605), IS(LIT), IS(PAGE),
	      SECONDS(35), NOT(PAGE), MINUTES(5)),
	SCENE("and had its reading", "+600S611L612I-612", FIND(UNSURE), SECONDS(605), IS(LIT),
	      IS(PAGE), SECONDS(5), FIND(0), SECONDS(2), NOT(LIT), MINUTES(5)),
	SCENE("none begins while a page is open", "+0S660I-660+720S750I-750", FIND(UNSURE), IS(LIT),
	      IS(PAGE), SECONDS(660), NOT(PAGE), MINUTES(5)),

	/* A sensor that does not answer */
	SCENE("it fails the page, which tries each minute", "+0S1L4F-4+60S61L65I-65", NOT(ON),
	      IS(LIT), IS(PAGE), SECONDS(4), FAILS, SECONDS(61), NOT(PAGE), MINUTES(3)),
	SCENE("and nobody asks any more", "+0S1L4F-4I10", NOT(ON), IS(LIT), IS(PAGE), SECONDS(4),
	      FAILS, SECONDS(6), NOT(PAGE), MINUTES(3)),
	SCENE("and the page opens again", "+0S1L4F-4I10+12S13L15I-15", NOT(ON), IS(LIT), IS(PAGE),
	      SECONDS(4), FAILS, SECONDS(6), NOT(PAGE), SECONDS(2), IS(PAGE), SECONDS(3), NOT(LIT)),
	SCENE("it fails a daily one, a period until the next", "+600S605I-605+1200S1201I-1201",
	      FIND(UNSURE), SECONDS(605), FAILS, FIND(0), MINUTES(14)),
	SCENE("it fails both", "+600S608F-608+660S661L670I-670", FIND(UNSURE), SECONDS(605),
	      IS(LIT), IS(PAGE), SECONDS(3), FAILS, FIND(0), SECONDS(62), NOT(PAGE), MINUTES(5)),

	/* The end */
	SCENE("a restart while the page is open", "+0S1L5I-5", IS(LIT), IS(PAGE), SECONDS(5),
	      IS(STOPPED), MINUTES(30)),
	SCENE("a restart in a daily one", "+600S605I-605", FIND(UNSURE), SECONDS(605), IS(STOPPED),
	      IS(LIT), IS(PAGE), MINUTES(30)),
};

struct watch {
	struct measure m;
	uint32_t now, start;
	bool light;
	uint8_t state;
	char seen[160];
};

static char letter(uint8_t state)
{
	static const char letters[] = {
		[DC_HR_IDLE] = 'I',	[DC_HR_SEARCHING] = 'S', [DC_HR_LIVE] = 'L',
		[DC_HR_NOT_WORN] = 'N', [DC_HR_FAILED] = 'F',
	};

	return state < sizeof(letters) ? letters[state] : '?';
}

static void note(struct watch *w)
{
	size_t n = strlen(w->seen);
	unsigned int second = (w->now - w->start) / 1000;
	uint8_t state = measure_state(&w->m);
	bool light = measure_light(&w->m);

	if (light && !w->light)
		n += (size_t)snprintf(w->seen + n, sizeof(w->seen) - n, "+%u%c", second,
				      letter(state));
	else if (state != w->state && !w->light)
		n += (size_t)snprintf(w->seen + n, sizeof(w->seen) - n, "%c%u", letter(state),
				      second);
	else if (state != w->state)
		n += (size_t)snprintf(w->seen + n, sizeof(w->seen) - n, "%u%c", second,
				      letter(state));
	if (!light && w->light && n < sizeof(w->seen))
		snprintf(w->seen + n, sizeof(w->seen) - n, "-%u", second);
	w->light = light;
	w->state = state;
}

static void play(const struct scene *sc, uint32_t start)
{
	static struct watch w;
	unsigned world = 0;

	memset(&w, 0, sizeof(w));
	w.now = w.start = start;
	measure_begin(&w.m, start, PERIOD_MS);
	measure_tell(&w.m, MEASURE_ON, true);
	for (const struct op *op = sc->ops; op < sc->ops + OPS && op->what != END; op++) {
		if (op->what == FACT || op->what == FACT_NOT)
			measure_tell(&w.m, (enum measure_fact)op->n, op->what == FACT);
		else if (op->what == WORLD)
			world = op->n;
		else if (op->what == FAIL)
			measure_failed(&w.m);
		note(&w);
		for (unsigned i = 0; op->what == WAIT && i < op->n; i++) {
			const struct measure_minute minute = {
				.clock_set = !(world & UNSET),
				.moving = (world & MOVES) != 0,
				.posed = !(world & BLIND),
				.as_left = (world & AWAY) != 0,
			};

			w.now += 1000;
			if (w.light) {
				(void)measure_second(&w.m, w.now, !(world & BARE),
						     world & BARE ? 0 : 60,
						     world & UNSURE ? 49 : 50);
				note(&w);
			}
			if ((w.now - w.start) % 60000 == 0) {
				measure_minute(&w.m, w.now, &minute);
				note(&w);
			}
		}
	}
	if (strcmp(w.seen, sc->seen) != 0) {
		CHECK(!"as the scene says");
		printf("  in \"%s\" from %u ms:\n  %s\n  not\n  %s\n", sc->name,
		       (unsigned int)start, w.seen, sc->seen);
	}
}

void test_measure_rules(void)
{
	for (size_t i = 0; i < DC_ARRAY_SIZE(scenes); i++) {
		play(&scenes[i], 1000);
		/* The uptime wraps in the middle of it */
		play(&scenes[i], 0u - 602500);
	}
}

/* ---------------------------------------------------------------- what a reading becomes */

void test_measure_readings(void)
{
	static struct measure m;
	unsigned told = 0, counted = 0, todo;
	uint32_t now = 5000;

	memset(&m, 0, sizeof(m));
	measure_begin(&m, now, PERIOD_MS);
	measure_tell(&m, MEASURE_LIT, true);
	measure_tell(&m, MEASURE_PAGE, true);
	/* Not 50 sure, no rate at all, and no skin */
	CHECK_EQ(measure_second(&m, now += 1000, true, 70, 49), 0);
	CHECK_EQ(measure_second(&m, now += 1000, true, 0, 90), 0);
	CHECK_EQ(measure_second(&m, now += 1000, false, 70, 90), 0);
	CHECK_EQ(measure_state(&m), DC_HR_SEARCHING);
	CHECK_EQ(measure_second(&m, now += 1000, true, 70, 50), MEASURE_TELL | MEASURE_COUNT);
	CHECK_EQ(measure_state(&m), DC_HR_LIVE);

	/* The same one is told every 5 s, and one in a minute counts */
	for (int i = 1; i <= 600; i++) {
		todo = measure_second(&m, now += 1000, true, 70, 50);
		CHECK_EQ((todo & MEASURE_TELL) != 0, i % 5 == 0);
		CHECK_EQ((todo & MEASURE_COUNT) != 0, i % 60 == 0);
	}
	/* Another one at once */
	CHECK_EQ(measure_second(&m, now += 1000, true, 71, 50), MEASURE_TELL);
	CHECK_EQ(measure_second(&m, now += 1000, true, 71, 51), MEASURE_TELL);
	CHECK_EQ(measure_second(&m, now += 1000, true, 71, 51), 0);
	for (int i = 0; i < 600; i++) {
		todo = measure_second(&m, now += 1000, true, (uint8_t)(60 + i % 2), 90);
		told += (todo & MEASURE_TELL) != 0;
		counted += (todo & MEASURE_COUNT) != 0;
	}
	CHECK_EQ(told, 600);
	CHECK_EQ(counted, 10);

	/* The page goes: one that was on its way is nothing any more */
	measure_tell(&m, MEASURE_PAGE, false);
	CHECK_EQ(measure_second(&m, now += 1000, true, 80, 90), 0);
	/* And open again within the minute it counts for no second one */
	measure_tell(&m, MEASURE_PAGE, true);
	CHECK_EQ(measure_second(&m, now += 1000, true, 80, 90), MEASURE_TELL);

	/* Where it was left is said for as long as it is off */
	CHECK_EQ(measure_second(&m, now += 1000, false, 0, 0), 0);
	CHECK_EQ(measure_second(&m, now += 1000, false, 0, 0), 0);
	CHECK_EQ(measure_second(&m, now += 1000, false, 0, 0), MEASURE_LEFT);
	CHECK_EQ(measure_second(&m, now += 1000, false, 0, 0), MEASURE_LEFT);
}

/* ---------------------------------------------------------------- anything */

static uint32_t s_random = 2463534242u;

static uint32_t random_below(uint32_t n)
{
	s_random ^= s_random << 13;
	s_random ^= s_random >> 17;
	s_random ^= s_random << 5;
	return s_random % n;
}

/* What the test itself remembers, apart from the rules */
struct model {
	bool fact[MEASURE_STOPPED + 1];
	/* A daily one may be under way: since when */
	bool daily;
	uint32_t daily_ms;
	/* The one before began then, as far as there was one */
	bool had_daily;
	uint32_t counted_ms;
	bool had_count;
};

static bool may(const struct model *o)
{
	return o->fact[MEASURE_ON] && !o->fact[MEASURE_CHARGING] && !o->fact[MEASURE_SAVING];
}

static bool page(const struct model *o)
{
	return o->fact[MEASURE_PAGE] && o->fact[MEASURE_LIT];
}

/* The light against the reasons, and the state against the light */
static void check_light(const struct measure *m, const struct model *o, uint32_t now)
{
	bool light = measure_light(m);
	uint8_t state = measure_state(m);

	if (o->fact[MEASURE_STOPPED])
		CHECK(!light);
	if (light && !page(o)) {
		CHECK(o->daily && may(o));
		CHECK(now - o->daily_ms <= MEASURE_DAILY_MS);
	}
	if (light)
		CHECK(state == DC_HR_SEARCHING || state == DC_HR_LIVE || state == DC_HR_NOT_WORN);
	else
		CHECK(state == DC_HR_IDLE || (state == DC_HR_FAILED && page(o)));
}

void test_measure_anything(void)
{
	static struct measure m;
	struct model o = { 0 };
	uint32_t now = 0u - 40000000u, events = 0, lights = 0, dailies = 0;
	int before = test_failures;

	memset(&m, 0, sizeof(m));
	measure_begin(&m, now, PERIOD_MS);
	for (; events < 60000 && test_failures == before; events++) {
		uint32_t what = random_below(100);
		bool light = measure_light(&m);

		if (what < 45) {
			bool skin = random_below(8) != 0;
			uint8_t confidence = (uint8_t)random_below(75);
			uint8_t bpm = (uint8_t)(random_below(3) ? 35 + random_below(176) : 0);
			unsigned todo;

			now += 1000;
			/* Without light none comes, but for one that was on its way */
			todo = measure_second(&m, now, skin, bpm, confidence);
			if (!light)
				CHECK_EQ(todo, 0);
			if (todo & (MEASURE_TELL | MEASURE_COUNT)) {
				CHECK(skin && bpm != 0 && confidence >= 50);
				o.daily = false;
			}
			if (todo & MEASURE_COUNT) {
				CHECK(!o.had_count || now - o.counted_ms >= MEASURE_COUNT_MS);
				o.had_count = true;
				o.counted_ms = now;
			}
		} else if (what < 75) {
			const struct measure_minute minute = {
				.clock_set = random_below(10) != 0,
				.moving = random_below(3) == 0,
				.posed = random_below(2) == 0,
				.as_left = random_below(4) == 0,
			};

			/* Mostly a minute later, and at times several at once, as clocks are set */
			now += random_below(4) ? random_below(60000) : random_below(3) * 1000;
			measure_minute(&m, now, &minute);
			if (measure_light(&m) && !light && !page(&o)) {
				CHECK(minute.clock_set);
				CHECK(!o.had_daily || now - o.daily_ms >= PERIOD_MS - 30000);
				o.had_daily = o.daily = true;
				o.daily_ms = now;
				dailies++;
			}
		} else if (what < 78) {
			measure_failed(&m);
			CHECK(!measure_light(&m));
		} else {
			/* A restart is rare, and after it the watch begins anew */
			uint32_t fact = random_below(100) ? random_below(MEASURE_STOPPED) :
							    MEASURE_STOPPED;
			bool so = fact == MEASURE_ON ? random_below(4) != 0 :
				  fact == MEASURE_CHARGING || fact == MEASURE_SAVING ?
						       random_below(4) == 0 :
						       random_below(2) != 0;

			o.fact[fact] = so;
			measure_tell(&m, (enum measure_fact)fact, so);
			/* A fact gives the light to the page alone */
			if (measure_light(&m) && !light)
				CHECK(page(&o));
		}
		if (o.daily &&
		    (!may(&o) || o.fact[MEASURE_STOPPED] || now - o.daily_ms > MEASURE_DAILY_MS))
			o.daily = false;
		lights += measure_light(&m) && !light;
		check_light(&m, &o, now);
		now += random_below(300);
	}
	if (test_failures != before)
		printf("  at event %u\n", (unsigned int)events);
	/* It was worth it */
	printf("  the light went on %u times, %u of them for the day\n", (unsigned int)lights,
	       (unsigned int)dailies);
	CHECK(lights > 500 && dailies > 100);
}
