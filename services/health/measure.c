// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The rules of when the heart rate is measured, measure.h.
 */
#include "health/measure.h"

#include "health/pulse.h"

#include "datacenter/topics/health.h"

/* A minute may come a little early, and is not worth another one */
#define EARLY_MS 30000U

static bool is(const struct measure *m, enum measure_fact fact)
{
	return (m->facts >> fact & 1u) != 0;
}

static bool page_wants(const struct measure *m)
{
	return is(m, MEASURE_PAGE) && is(m, MEASURE_LIT);
}

/* What a daily measurement neither begins nor goes on with */
static bool daily_may(const struct measure *m)
{
	return is(m, MEASURE_ON) && !is(m, MEASURE_CHARGING) && !is(m, MEASURE_SAVING);
}

bool measure_light(const struct measure *m)
{
	return !is(m, MEASURE_STOPPED) && !m->failed && (page_wants(m) || m->daily);
}

/* After anything that may have changed the reasons */
static void look(struct measure *m)
{
	bool light;

	if (!daily_may(m) || is(m, MEASURE_STOPPED))
		m->daily = false;
	/* Nobody is there any more to be told of it */
	if (!page_wants(m))
		m->failed = false;
	light = measure_light(m);
	if (light && !m->light) {
		m->bare = 0;
		m->sure = false;
	}
	m->light = light;
}

void measure_begin(struct measure *m, uint32_t now, uint32_t period_ms)
{
	m->period_ms = period_ms;
	m->daily_ms = now;
}

void measure_tell(struct measure *m, enum measure_fact fact, bool so)
{
	/* What somebody does who has the watch in hand. The screen does not say what lit it */
	if (so != is(m, fact) && (fact == MEASURE_CHARGING || (fact == MEASURE_LIT && so)))
		m->used = true;
	if (so)
		m->facts |= 1u << fact;
	else
		m->facts &= ~(1u << fact);
	look(m);
}

static bool is_over(const struct measure *m, uint32_t now)
{
	/* With another second it would be longer */
	return m->daily && now - m->daily_ms + 1000 > MEASURE_DAILY_MS;
}

void measure_minute(struct measure *m, uint32_t now, const struct measure_minute *minute)
{
	if (is_over(m, now))
		m->daily = false;
	if (minute->posed ? !minute->as_left : m->used)
		m->off = false;
	/* Another try for the page */
	m->failed = false;
	look(m);
	/* With the light on for the page there is a reading without this */
	if (m->light || !daily_may(m) || is(m, MEASURE_STOPPED) || !minute->clock_set || m->off ||
	    now - m->daily_ms + EARLY_MS < m->period_ms) {
		m->waits = false;
		return;
	}
	if (minute->moving) {
		if (!m->waits)
			m->waits_ms = now;
		m->waits = true;
		if (now - m->waits_ms + EARLY_MS < MEASURE_MOVING_MS)
			return;
	}
	m->waits = false;
	m->daily = true;
	m->daily_ms = now;
	look(m);
}

static unsigned take(struct measure *m, uint32_t now, uint8_t bpm, uint8_t confidence)
{
	unsigned todo = 0;

	m->sure = true;
	m->sure_ms = now;
	/* A page's reading does for the daily one too, and the next is a period after it */
	if (!m->daily)
		m->daily_ms = now;
	m->daily = false;
	if (!m->told || bpm != m->told_bpm || confidence != m->told_confidence ||
	    now - m->told_ms >= MEASURE_TELL_MS) {
		m->told = true;
		m->told_bpm = bpm;
		m->told_confidence = confidence;
		m->told_ms = now;
		todo |= MEASURE_TELL;
	}
	if (!m->counted || now - m->counted_ms >= MEASURE_COUNT_MS) {
		m->counted = true;
		m->counted_ms = now;
		todo |= MEASURE_COUNT;
	}
	return todo;
}

unsigned measure_second(struct measure *m, uint32_t now, bool skin, uint8_t bpm, uint8_t confidence)
{
	unsigned todo = 0;

	/* One that was on its way as the reason for it went */
	if (!m->light)
		return 0;
	if (skin) {
		m->bare = 0;
		m->off = false;
	} else if (m->bare < MEASURE_BARE_S) {
		m->bare++;
	}
	if (m->bare >= MEASURE_BARE_S) {
		m->off = true;
		m->used = false;
		m->daily = false;
		todo |= MEASURE_LEFT;
	}
	if (skin && bpm != 0 && confidence >= PULSE_SURE)
		todo |= take(m, now, bpm, confidence);
	else if (m->sure && (!skin || now - m->sure_ms >= MEASURE_LIVE_MS))
		m->sure = false;
	if (is_over(m, now))
		m->daily = false;
	look(m);
	return todo;
}

void measure_failed(struct measure *m)
{
	m->daily = false;
	m->failed = true;
	look(m);
}

uint8_t measure_state(const struct measure *m)
{
	if (!m->light)
		return m->failed ? DC_HR_FAILED : DC_HR_IDLE;
	if (m->bare >= MEASURE_BARE_S)
		return DC_HR_NOT_WORN;
	return m->sure ? DC_HR_LIVE : DC_HR_SEARCHING;
}
