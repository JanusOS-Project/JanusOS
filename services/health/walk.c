// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Recognize walking in the magnitude of the wrist's acceleration.
 *
 * The conditions follow the idea of Straczkiewicz, Huang and Onnela, "A 'one-size-fits-most'
 * walking recognition method for smartphones, smartwatches, and wearable accelerometers", npj
 * Digital Medicine 6, 2023: enough amplitude, one dominant step rhythm, for several seconds. They
 * take a wavelet transform of a whole recording. Here it is a short Fourier transform once a
 * second, with the repetition of the strides as a second sign. No code of theirs is used.
 */
#include "health/walk.h"

/* Readings between two looks */
#define TICK 12U
#define HALF (WALK_WINDOW / 2)

/*
 * Rhythms, in units of 12.5 Hz / WALK_WINDOW = 0.195 Hz. Steps come at 1.2 to 2.3 Hz in walking.
 * Nobody walks faster than that: up to 3.3 Hz it is a run.
 */
#define FIRST 6U
#define WALK  12U
#define LAST  17U
/*
 * The shock of a foot is short and has strong harmonics. A rhythm faster than walking is one of its
 * own only if it has this many percent of the power of the strongest one within it.
 */
#define HARMONIC 250U

/*
 * From the least to the greatest reading in a second, 1024 is 1 g. A step shakes a wrist by 0.3 g
 * and more, and the mean over 80 ms that arrives here has lost a part of that. A runner leaves the
 * ground, where nothing pulls at the wrist: the readings go from near 0 to well above 1 g.
 */
#define WALK_MIN 205
#define RUN_MIN	 1024
/*
 * The last seconds that must each have this strength. A walk begins only if all in the window do:
 * after a rest, a few strokes would be all the movement in it, and follow any rhythm.
 */
#define RECENT 3U
#define ALL    (WALK_WINDOW / TICK)

/* Percent of the movement that must follow the rhythm: to begin a walk, and to go on with it */
#define BEGIN 45U
#define GO_ON 33U

/* Looks in a row that begin a walk. Together they see 6.1 s */
#define LOOKS 2U
_Static_assert(WALK_WINDOW + (LOOKS - 1) * TICK == WALK_CONFIRM, "what the looks see");
/* Looks without a sign of it that a walk outlives: a door or a turn, but two walks stay two */
#define LOSE (WALK_HELD - 1)

enum sign {
	NONE,
	GOES_ON,
	BEGINS,
};

/* 4096 cos(2 pi i / WALK_WINDOW) */
static const int16_t cosine[WALK_WINDOW] = {
	4096,  4076,  4017,  3920,  3784,  3612,  3406,	 3166,	2896,  2598,  2276,  1931,  1567,
	1189,  799,   401,   0,	    -401,  -799,  -1189, -1567, -1931, -2276, -2598, -2896, -3166,
	-3406, -3612, -3784, -3920, -4017, -4076, -4096, -4076, -4017, -3920, -3784, -3612, -3406,
	-3166, -2896, -2598, -2276, -1931, -1567, -1189, -799,	-401,  0,     401,   799,   1189,
	1567,  1931,  2276,  2598,  2896,  3166,  3406,	 3612,	3784,  3920,  4017,  4076,
};

/* The magnitude with 1024 for 1 g, from its square with 8192: below 2^13 whatever comes in */
static int16_t magnitude(uint32_t squared)
{
	uint32_t root = 0;

	squared /= 64;
	for (uint32_t bit = 1U << 12; bit != 0; bit >>= 1) {
		if ((root | bit) * (root | bit) <= squared)
			root |= bit;
	}
	return (int16_t)root;
}

/* What it says about walking if this part of the whole movement follows the rhythm */
static enum sign judge(uint64_t part, uint64_t whole)
{
	if (part * 100 >= whole * BEGIN)
		return BEGINS;
	return part * 100 >= whole * GO_ON ? GOES_ON : NONE;
}

/* The least amplitude of the last seconds */
static int amplitude(const int16_t *x, unsigned seconds)
{
	int least = INT16_MAX;

	for (unsigned s = 0; s < seconds; s++) {
		const int16_t *second = x + WALK_WINDOW - (s + 1) * TICK;
		int low = second[0], high = second[0];

		for (unsigned i = 1; i < TICK; i++) {
			low = second[i] < low ? second[i] : low;
			high = second[i] > high ? second[i] : high;
		}
		least = high - low < least ? high - low : least;
	}
	return least;
}

/*
 * The power of a rhythm. even and odd are the sums and the differences of the readings at the same
 * distance from the middle of the window. No sum exceeds 2^31: the 32 weights of the window add up
 * to 16, a reading is below 2^13, and two of them and a cosine make 2^30.
 */
static uint64_t power_of(const int16_t *even, const int16_t *odd, unsigned rhythm)
{
	int32_t re = 0, im = 0;

	for (unsigned i = 0, angle = 0; i < HALF; i++, angle += rhythm) {
		re += even[i] * cosine[angle % WALK_WINDOW];
		im += odd[i] * cosine[(angle + 3 * WALK_WINDOW / 4) % WALK_WINDOW];
	}
	re /= 64;
	im /= 64;
	return (uint64_t)((int64_t)re * re + (int64_t)im * im);
}

/*
 * The step rhythm, 0 if there is none, and what its share of the movement says. A Hann window
 * spreads a rhythm over three neighbors, which hold it together.
 */
static unsigned find_rhythm(const int16_t *x, enum sign *sign)
{
	int16_t even[HALF], odd[HALF];
	uint64_t power[LAST + 2], energy, best = 0;
	unsigned rhythm = 0;

	/* The window is 0 at x[0], the one reading without a partner */
	even[0] = x[HALF];
	odd[0] = 0;
	energy = (uint64_t)(x[HALF] * x[HALF]);
	for (unsigned i = 1; i < HALF; i++) {
		int32_t after = x[HALF + i] * (4096 + cosine[i]) / 8192;
		int32_t before = x[HALF - i] * (4096 + cosine[i]) / 8192;

		even[i] = (int16_t)(after + before);
		odd[i] = (int16_t)(after - before);
		energy += (uint64_t)(after * after + before * before);
	}
	for (unsigned k = FIRST - 1; k <= LAST + 1; k++)
		power[k] = power_of(even, odd, k);
	for (unsigned k = FIRST; k <= LAST; k++) {
		if (k == WALK + 1)
			best = best * HARMONIC / 100;
		if (power[k] > best && power[k] >= power[k - 1] && power[k] >= power[k + 1]) {
			best = power[k];
			rhythm = k;
		}
	}
	/* The powers of all rhythms sum to HALF times the energy, here at the cosine's scale */
	if (rhythm != 0)
		*sign = judge(power[rhythm - 1] + power[rhythm] + power[rhythm + 1],
			      energy * HALF * 4096);
	return rhythm;
}

/*
 * How well the movement repeats after two steps, when the same foot and the same arm are back.
 * That holds also where an arm that swings hides the single step.
 */
static enum sign find_stride(const int16_t *x, unsigned rhythm)
{
	/* The lags whose rhythm rounds to this one */
	unsigned lag = 4 * WALK_WINDOW / (2 * rhythm + 1);
	unsigned last = (4 * WALK_WINDOW + 2 * rhythm - 2) / (2 * rhythm - 1);
	enum sign best = NONE;

	for (; lag <= last && best != BEGINS; lag++) {
		int64_t both = 0, energy = 0;
		enum sign sign;

		for (unsigned i = lag; i < WALK_WINDOW; i++) {
			both += x[i] * x[i - lag];
			energy += x[i] * x[i] + x[i - lag] * x[i - lag];
		}
		sign = both > 0 ? judge(2 * (uint64_t)both, (uint64_t)energy) : NONE;
		best = sign > best ? sign : best;
	}
	return best;
}

/* What the window shows */
static enum sign look(const struct walk *w)
{
	int16_t x[WALK_WINDOW];
	enum sign sign = NONE, stride;
	int32_t mean = 0;
	unsigned rhythm;
	int least, needed;

	for (unsigned i = 0; i < WALK_WINDOW; i++) {
		x[i] = w->ring[(w->at + i) % WALK_WINDOW];
		mean += x[i];
	}
	mean /= (int32_t)WALK_WINDOW;
	for (unsigned i = 0; i < WALK_WINDOW; i++)
		x[i] -= (int16_t)mean;
	/* Most of a day ends here, before anything that takes time */
	least = amplitude(x, RECENT);
	if (least < WALK_MIN)
		return NONE;
	rhythm = find_rhythm(x, &sign);
	needed = rhythm > WALK ? RUN_MIN : WALK_MIN;
	if (rhythm == 0 || least < needed)
		return NONE;
	if (sign != BEGINS) {
		stride = find_stride(x, rhythm);
		sign = stride > sign ? stride : sign;
	}
	if (sign == BEGINS && amplitude(x, ALL) < needed)
		sign = GOES_ON;
	return sign;
}

/* A walk is confirmed, or goes on after a pause: what was held for it counts */
static unsigned release(struct walk *w)
{
	unsigned steps = 0;

	for (unsigned i = 0; i < WALK_HELD; i++) {
		steps += w->held[i];
		w->held[i] = 0;
	}
	return steps;
}

unsigned walk_feed(struct walk *w, uint32_t squared, unsigned steps)
{
	unsigned sure = 0;
	enum sign sign;

	w->ring[w->at] = magnitude(squared);
	w->at = (w->at + 1) % WALK_WINDOW;
	if (w->filled < WALK_WINDOW)
		w->filled++;
	if (w->walking && w->since == 0)
		sure = steps;
	else
		w->held[0] += (uint8_t)steps;
	if (++w->used < TICK)
		return sure;

	w->used = 0;
	sign = w->filled == WALK_WINDOW ? look(w) : NONE;
	if (sign != BEGINS)
		w->run = 0;
	else if (w->run < LOOKS)
		w->run++;
	if (w->run == LOOKS || (w->walking && sign != NONE)) {
		sure += release(w);
		w->walking = true;
		w->since = 0;
	} else if (w->walking && ++w->since > LOSE) {
		w->walking = false;
	}
	for (unsigned i = WALK_HELD - 1; i > 0; i--)
		w->held[i] = w->held[i - 1];
	w->held[0] = 0;
	return sure;
}
