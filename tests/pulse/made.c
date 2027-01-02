// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Makes a second of light and movement after the other, by nothing but a seed and some phases.
 */
#include "made.h"

uint32_t made_random(struct made *m, uint32_t n)
{
	m->seed ^= m->seed << 13;
	m->seed ^= m->seed >> 17;
	m->seed ^= m->seed << 5;
	return m->seed % n;
}

/* 1000 times the sine of a phase, by Bhaskara's formula: within 2 */
static int wave(uint32_t phase)
{
	int degrees = (int)((phase >> 16) * 360 >> 16), half = degrees % 180,
	    part = half * (180 - half);
	int up = 4000 * part / (40500 - part);

	return degrees < 180 ? up : -up;
}

/* A bell shape around 0: the sum of four throws */
static int noise(struct made *m, int peak)
{
	int sum = 0;

	if (peak == 0)
		return 0;
	for (int i = 0; i < 4; i++)
		sum += (int)made_random(m, (uint32_t)(2 * peak) + 1) - peak;
	return sum / 2;
}

/* How far a phase goes in 20 ms at so many hundredths a minute */
static uint32_t turn(int per_minute)
{
	return (uint32_t)(((uint64_t)(uint32_t)per_minute << 32) / (6000 * PULSE_MOTION_HZ));
}

struct made made_rest(int bpm)
{
	struct made m = {
		.light = 12000,
		.noise = 2,
		.bpm = bpm * 100,
		.pulse = 100,
		.second = 40,
		.uneven = 3,
		.breaths = 1400,
		.breathing = 40,
		.swing = 50,
		.missing = 1U << MADE_GAP_1 | 1U << MADE_GAP_2,
		.seed = 0x6a616e75,
	};

	for (unsigned i = 0; i < MADE_SECONDS; i++)
		m.was[i] = m.bpm;
	return m;
}

int made_heart(const struct made *m)
{
	int sum = 0;

	for (unsigned i = 0; i < MADE_SECONDS; i++)
		sum += m->was[i];
	return (sum + MADE_SECONDS * 50) / (MADE_SECONDS * 100);
}

/* Of the light, in 1 / 10000000 */
static int moved_light(const struct made *m)
{
	uint32_t late = m->beat - (1U << 30);
	int parts = 0;

	/* More blood is less light */
	parts -= m->pulse * (wave(m->beat) * (100 - m->second) + wave(2 * late) * m->second) / 200;
	/* In is quicker than out */
	parts += m->breathing *
		 (wave(m->breath) * 10 + wave(2 * m->breath) * 4 + wave(3 * m->breath)) / 20;
	/* The light follows an arm a little late, and not as the accelerometer does */
	parts += m->stepping *
		 (wave(m->step - (1U << 29)) * (100 - m->swing) +
		  wave(m->step / 2 + m->at) * m->swing) /
		 200;
	parts += m->waved * wave(m->wave + (1U << 28)) / 2;
	return parts;
}

void made_second(struct made *m, struct pulse_second *s)
{
	int sum = 0;

	for (unsigned i = 0; i < PULSE_MOTION_HZ; i++) {
		struct motion_sample *a = &s->motion[i];
		uint32_t before = m->beat, step = m->step;

		if (i % 2 == 0) {
			int64_t light = m->light + (int64_t)m->light * moved_light(m) / 10000000 +
					noise(m, m->noise);

			s->light[i / 2] = (m->missing >> (i / 2) & 1) != 0 ? PULSE_MISSING :
					  light < 0			   ? 0 :
					  light >= PULSE_MISSING	   ? PULSE_MISSING - 1 :
									     (uint16_t)light;
		}
		/* A foot's shock has a harmonic, and the arm swings once in two steps */
		a->x = (int16_t)(m->shake * wave(step / 2 + m->at) / 4000 +
				 m->waving * wave(m->wave) / 2000 + noise(m, 3));
		a->y = (int16_t)(m->shake * wave(2 * step + (1U << 30)) / 4000 + noise(m, 3));
		a->z = (int16_t)(1000 + m->shake * wave(step) / 2000 +
				 m->waving * wave(2 * m->wave) / 4000 + noise(m, 3));

		sum += m->bpm + m->off;
		m->beat += turn(m->bpm + m->off);
		if (m->beat < before && m->uneven > 0)
			m->off = m->bpm *
				 ((int)made_random(m, (uint32_t)(2 * m->uneven) + 1) - m->uneven) /
				 100;
		m->breath += turn(m->breaths);
		/* step counts two steps in one turn of its half */
		if ((uint32_t)(step + turn(m->steps)) < step)
			m->at ^= 1U << 31;
		m->step += turn(m->steps);
		/* Nobody waves evenly: each time takes as long as it likes */
		if ((uint32_t)(m->wave + turn(m->waves)) < m->wave || m->waves == 0)
			m->waves = 3000 + (int)made_random(m, 9000);
		m->wave += turn(m->waves);
	}
	m->bpm += m->faster;
	for (unsigned i = MADE_SECONDS - 1; i > 0; i--)
		m->was[i] = m->was[i - 1];
	m->was[0] = sum / (int)PULSE_MOTION_HZ;
}
