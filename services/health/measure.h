/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * When the heart rate sensor's light is on and what becomes of a second of readings: the rules
 * alone, without a clock, a sensor or a topic. docs/architecture/heart-rate.md, "When it measures".
 *
 * There are two reasons for the light. The page's holds while its page is open and the screen lit.
 * The daily one begins at a minute and ends with the first sure reading, after 30 s, where there is
 * no skin, and as soon as it could not begin any more. With both there is one measurement, which
 * goes on until neither is left. Without one the light is off.
 *
 * All times are the uptime in ms, modulo 2^32, so that a clock that is set changes nothing here.
 */
#ifndef JANUS_HEALTH_MEASURE_H
#define JANUS_HEALTH_MEASURE_H

#include <stdbool.h>
#include <stdint.h>

/* The longest daily measurement */
#define MEASURE_DAILY_MS 30000U
/* How long an arm that moves puts it off */
#define MEASURE_MOVING_MS 300000U
/* Seconds without skin after which nobody wears it */
#define MEASURE_BARE_S 3U
/* So long after the last sure one a measurement is searching again */
#define MEASURE_LIVE_MS 5000U
/* A reading like the one before is told again after so long, and one counts in so long */
#define MEASURE_TELL_MS	 5000U
#define MEASURE_COUNT_MS 60000U

/* What is so or not so now. All of it is false at the start */
enum measure_fact {
	MEASURE_PAGE, /* A page shows the heart rate */
	MEASURE_LIT, /* The screen is lit */
	MEASURE_ON, /* settings/heart.on */
	MEASURE_CHARGING, /* On a charger */
	MEASURE_SAVING, /* Power saving is on */
	MEASURE_STOPPED, /* The system restarts or turns off */
};

/* What the clock's minute finds */
struct measure_minute {
	/* The clock shows a time that somebody has set */
	bool clock_set;
	/* The arm moves */
	bool moving;
	/* How the watch lies is known, and how it lay as measure_second() said MEASURE_LEFT last */
	bool posed;
	/* And it is the same. If not known, it is until the screen is lit or the charger changes */
	bool as_left;
};

/* What is remembered. Start with zeroed storage and measure_begin() */
struct measure {
	/* Bit i for enum measure_fact i */
	uint32_t facts;
	/* Between two daily measurements */
	uint32_t period_ms;
	/* The light was on at the last look, and the sensor failed the page */
	bool light, failed;
	/* The daily reason holds, since when; or when the last one began or a page had a reading */
	bool daily;
	uint32_t daily_ms;
	/* It was due while the arm moved, since when */
	bool waits;
	uint32_t waits_ms;
	/* It was found off the arm, and nobody has put it on since. Somebody has used it since */
	bool off, used;
	/* Of this measurement: seconds without skin in a row, and the last sure reading */
	uint8_t bare;
	bool sure;
	uint32_t sure_ms;
	/* The reading told last and the one counted last */
	bool told, counted;
	uint8_t told_bpm, told_confidence;
	uint32_t told_ms, counted_ms;
};

/* At the start: the first daily measurement is due a period from now */
void measure_begin(struct measure *m, uint32_t now, uint32_t period_ms);

void measure_tell(struct measure *m, enum measure_fact fact, bool so);

/* At each time/clock. Sooner, later and twice all do no harm */
void measure_minute(struct measure *m, uint32_t now, const struct measure_minute *minute);

/* What is to be done with a second */
enum {
	/* The reading goes to health/hr */
	MEASURE_TELL = 1 << 0,
	/* And into the history */
	MEASURE_COUNT = 1 << 1,
	/* The watch is off the arm: remember how it lies */
	MEASURE_LEFT = 1 << 2,
};

/* A second of the sensor: on skin or not, and the rate in it, 0 for none. Returns a set of these */
unsigned measure_second(struct measure *m, uint32_t now, bool skin, uint8_t bpm,
			uint8_t confidence);

/* The sensor could not be started or has ended by itself. It is tried again at the next minute, as
 * the page opens again and as the screen lights up, and for a daily one a period later */
void measure_failed(struct measure *m);

/* Whether the light is to be on */
bool measure_light(const struct measure *m);

/* What "health/hr_measure" says now, an enum dc_hr_measure_state */
uint8_t measure_state(const struct measure *m);

#endif
