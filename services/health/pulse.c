// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The heart rate out of light and movement.
 *
 * For each rate a heart can have there is how likely it is the heart's now. With each second some
 * of that goes over to the rates beside it, as far as a heart changes in a second. Then each rate
 * gains by how much of all the change in the light of the last eight seconds a pulse of that rate
 * explains, without what the movement of the arm explains as well. So a rhythm that movement hides
 * is neither believed nor lost: what was known before stays where it was, and gets less sure.
 *
 * docs/development/pulse.md has the reasons, what it was compared with, and how good it is.
 */
#include "health/pulse.h"

#include <stdbool.h>
#include <string.h>

/* The last seconds looked at. Fewer tell two rhythms apart worse, more are late after a change */
#define SECONDS 8U
#define SPAN	(SECONDS * PULSE_HZ)
/* From so many on there is enough to see a rhythm in */
#define ENOUGH 4U
/* A second with fewer readings than this is none */
#define READINGS 15U

/* The transform, and how many of its lines are used: up to twice the highest rate */
#define POINTS 512U
#define LINES  145U
/* 1 in the shares of this file */
#define ONE 32768U

#define RATES (PULSE_BPM_MAX - PULSE_BPM_MIN + 1)
/* The sum of all that is believed */
#define BELIEF (1U << 24)

/* Most hearts of most days beat at about this, and it is where the search begins */
#define USUAL 75U
/*
 * How much of what is believed of a rate goes over to the next one in a second, of ONE: two beats
 * a minute, and seldom more. And how much is given up altogether, in thousandths, for the heart
 * that did something else.
 */
#define SPREAD 19875U
#define GIVEN  5U

/*
 * Of the change in the light, in thousandths: what a rhythm explains by chance, and what it
 * explains at most, as something else may be wrong too. And how much the second harmonic of a pulse
 * counts, which it always has, up to how many times the first: that alone is no pulse but
 * something twice as fast.
 */
#define CHANCE	 40U
#define CERTAIN	 950U
#define HARMONIC 700U
#define TIMES	 3U
/*
 * A hand that does something shakes the light for a second, and the eight would be lost with it. So
 * a reading weighs the less the louder it is about it: as little as the mean square of the changes,
 * up to BESIDE to each side of it, is more than LOUDER tenths of what it is in the QUIETER percent.
 */
#define BESIDE	12U
#define QUIETER 30U
#define LOUDER	20U
/*
 * And once it lies still again for SINCE seconds, only those are looked at. A second is loud if the
 * light changes in it by more than RESTLESS times the mean square of the second quietest one.
 */
#define RESTLESS 4U
#define SINCE	 5U
/*
 * The first look at a pulse counts as so many: all of the seconds in it are new, where each later
 * one has a single new second.
 */
#define FIRST 3U
/*
 * The sensor makes up some change itself, as much of it at one speed as at another. What is faster
 * than any pulse, in the lines from FASTER to FASTEST, tells how much. More than LOUDEST of ALL in
 * a reading, 200 millionths of the light, is something else. OWN percent of it are not counted as
 * change, and a line is only what there is above so many times the mean of it: a pulse may be
 * weaker than all the noise together, but not than that in its line.
 */
#define ALL	(1U << 22)
#define FASTER	130U
#define FASTEST 249U
#define LOUDEST (ALL / 5000)
#define OWN	70U
#define ABOVE	4U
/*
 * A rate may be the harmonic of a slower rhythm: of the pulse itself, or of breathing, which moves
 * the light more than a pulse does. So what there is at a half of a rate takes from it, by half
 * when it is so many times as strong, and so does a third where that is slower than any heart.
 */
#define HALF  3U
#define THIRD 8U

/*
 * A rate is given for so many seconds more while nothing of it is seen, which is less than SEEN
 * thousandths of the change. One that was not clearly seen for so many is forgotten: until then it
 * is found again at once when movement no longer hides it.
 */
#define HOLD   4U
#define SEEN   50U
#define MEMORY 20U
#define CLEAR  100U

/*
 * What is believed is the rate of some seconds ago, as most of its light is from then. The one of
 * now is the strongest up to ASIDE beats a minute to each side of it in the last NEWEST changes,
 * of which those near the end weigh most: RISE percent of them weigh more and more. If less than
 * CALM percent are left of them without what is loud, they say less than what is believed.
 */
#define NEWEST (5U * PULSE_HZ - 1)
#define RISE   90U
#define ASIDE  14U
#define STEP   2U
#define CALM   85U

/*
 * Movement takes a rhythm out of the light altogether if it is nearly as strong as the strongest of
 * the movement, and by half at an eighth of that: STRONG / 100 x / (x + top / WEAK). On an arm that
 * shakes by QUIET mg it takes half of that, and nothing on one that lies, as the heart itself moves
 * it a little. From MOVING on it has to take so much that no rhythm of the arm is left.
 */
#define STRONG 125U
#define WEAK   5U
#define QUIET  20U
/*
 * A walk swings the arm once in two steps, which the accelerometer shows little of and the light
 * much. A strongest rhythm of movement from this one on, in beats a minute, is taken for the steps,
 * a slower one for the swing. All multiples of the swing are the walk's, as far as the strongest
 * one is a rhythm at all: none at RHYTHM_MIN percent of all movement and all at RHYTHM_MAX.
 */
#define STEPS	   75U
#define RHYTHM_MIN 20U
#define RHYTHM_MAX 40U
/* A line of the transform is so wide to each side */
#define WIDTH 6U

/*
 * At rest an arm shakes by less than this, in mg, and in the slowest walk by more: the mean over
 * the seconds of what it shakes in each. Turning it slowly is no exertion.
 */
#define MOVING 80U

/* 32767 sin(2 pi i / POINTS), a quarter of it */
static const int16_t quarter[POINTS / 4 + 1] = {
	0,     402,   804,   1206,  1608,  2009,  2410,	 2811,	3212,  3612,  4011,  4410,  4808,
	5205,  5602,  5998,  6393,  6786,  7179,  7571,	 7962,	8351,  8739,  9126,  9512,  9896,
	10278, 10659, 11039, 11417, 11793, 12167, 12539, 12910, 13279, 13645, 14010, 14372, 14732,
	15090, 15446, 15800, 16151, 16499, 16846, 17189, 17530, 17869, 18204, 18537, 18868, 19195,
	19519, 19841, 20159, 20475, 20787, 21096, 21403, 21705, 22005, 22301, 22594, 22884, 23170,
	23452, 23731, 24007, 24279, 24547, 24811, 25072, 25329, 25582, 25832, 26077, 26319, 26556,
	26790, 27019, 27245, 27466, 27683, 27896, 28105, 28310, 28510, 28706, 28898, 29085, 29268,
	29447, 29621, 29791, 29956, 30117, 30273, 30424, 30571, 30714, 30852, 30985, 31113, 31237,
	31356, 31470, 31580, 31685, 31785, 31880, 31971, 32057, 32137, 32213, 32285, 32351, 32412,
	32469, 32521, 32567, 32609, 32646, 32678, 32705, 32728, 32745, 32757, 32765, 32767,
};

/* How strong a rhythm is so many lines beside its own, of 256, when SPAN of them are weighed */
static const uint8_t flank[] = { 255, 210, 113, 36, 5 };

/* The last seconds, the newest at the end, a sample of movement to each of light */
static struct {
	uint16_t light[SPAN];
	struct motion_sample moved[SPAN];
	/* How much the arm shook in each second, in mg squared */
	uint32_t shook[SECONDS];
	/* Seconds of each, and seconds since something was seen of the rate, and since it was
	 * clear */
	uint8_t lit, felt, unseen, faint;
	/* Nothing has been looked at since nothing was known */
	bool begun, first;
} past;

static uint32_t belief[RATES];

/* Of each line of the transform: its share of the change in the light, in 1 / 65536, what of that
 * is not the movement's, and the movement's strength */
static uint32_t share[LINES], kept[LINES], moves[LINES];

static union {
	struct line {
		int32_t re, im;
	} line[POINTS];
	uint64_t likely[RATES];
	uint32_t loud[SPAN];
	int32_t upto[SPAN];
} work;

/* The change from each reading to the next, and how much each reading weighs, of ONE */
static int32_t change[SPAN];
static int16_t weight[SPAN];
/* The last of the changes, how many they are, and how many are left of them without what is loud,
 * in 256ths */
static int32_t newest[NEWEST];
static uint8_t newer;
static uint16_t calm;
/* For how much of them that is, of 65536: less where the loud ones weigh less */
static uint32_t heard;

/* ONE times the sine of i / (2 * POINTS) of a turn, up to half a turn */
static uint32_t sine(unsigned i)
{
	unsigned at = i / 2, next = (i + 1) / 2;

	at = at < POINTS / 4 ? at : POINTS / 2 - at;
	next = next < POINTS / 4 ? next : POINTS / 2 - next;
	return ((uint32_t)quarter[at] + (uint32_t)quarter[next]) / 2;
}

/*
 * How much each of count readings weighs, of ONE: nothing at both ends, so that it does not matter
 * where in a beat they cut. It is the square of half a sine wave.
 */
static void find_weights(unsigned count)
{
	for (unsigned i = 0; i < count; i++) {
		uint32_t w = sine((2 * i + 1) * (POINTS / 2) / count);

		weight[i] = (int16_t)(w * w / ONE);
	}
}

/* Where the next one goes, with the bits of its number the other way around */
static unsigned next_place(unsigned at)
{
	unsigned bit = POINTS / 2;

	for (; (at & bit) != 0; bit /= 2)
		at ^= bit;
	return at ^ bit;
}

/*
 * The transform in place, of POINTS / 2 numbers at next_place() after next_place() and as many
 * zeros between them, which need not be there. It gives 1 / SCALE of it: what each step adds it
 * halves again, but for the first two.
 */
#define SCALE_BITS 7U
#define SCALE	   (1U << SCALE_BITS)
_Static_assert(SCALE == POINTS / 4, "two steps less than there are");
static void transform(struct line *x)
{
	/* Two steps at once: every second one of the four is 0 */
	for (struct line *a = x; a < x + POINTS; a += 4) {
		struct line one = a[0], other = a[2];

		a[0] = (struct line){ one.re + other.re, one.im + other.im };
		a[1] = (struct line){ one.re + other.im, one.im - other.re };
		a[2] = (struct line){ one.re - other.re, one.im - other.im };
		a[3] = (struct line){ one.re - other.im, one.im + other.re };
	}
	for (unsigned half = 4; half < POINTS; half *= 2) {
		const unsigned step = POINTS / 2 / half;

		for (unsigned k = 0, turn = 0; k < half; k++, turn += step) {
			bool back = turn > POINTS / 4;
			/* In 1 / (1 << 31): of a product with them the upper half is half of it */
			int32_t s = quarter[back ? POINTS / 2 - turn : turn] * 65536;
			int32_t c = back ? quarter[turn - POINTS / 4] * -65536 :
					   quarter[POINTS / 4 - turn] * 65536;

			for (struct line *a = &x[k]; a < x + POINTS; a += 2 * half) {
				struct line *b = a + half;
				int32_t re =
					(int32_t)(((int64_t)b->re * c + (int64_t)b->im * s) >> 32);
				int32_t im =
					(int32_t)(((int64_t)b->im * c - (int64_t)b->re * s) >> 32);
				int32_t to_re = a->re >> 1, to_im = a->im >> 1;

				a->re = to_re + re;
				a->im = to_im + im;
				b->re = to_re - re;
				b->im = to_im - im;
			}
		}
	}
}

static uint64_t power(int32_t re, int32_t im)
{
	return (uint64_t)((int64_t)re * re) + (uint64_t)((int64_t)im * im);
}

/* How far apart two counts are, of their mean, 65536 for no light at one of them */
static uint32_t apart(uint32_t a, uint32_t b)
{
	return a == b ? 0 : ((a > b ? a - b : b - a) << 16) / (a + b);
}

/*
 * The lamp's strength may change between two seconds, and all counts with it. That shows as a step
 * at least twice as high as any between two readings near it. Then what there is from before is
 * brought to the new strength.
 */
static void follow_lamp(const uint16_t *now)
{
	const uint16_t *before = &past.light[SPAN - PULSE_HZ / 2];
	uint32_t step, most = 0, from = PULSE_MISSING, to = PULSE_MISSING;

	for (unsigned i = 0; i < PULSE_HZ / 2; i++) {
		if (before[i] == PULSE_MISSING)
			continue;
		if (from != PULSE_MISSING) {
			step = apart(from, before[i]);
			most = step > most ? step : most;
		}
		from = before[i];
	}
	for (unsigned i = PULSE_HZ / 2; i > 0; i--) {
		if (now[i - 1] == PULSE_MISSING)
			continue;
		if (to != PULSE_MISSING) {
			step = apart(to, now[i - 1]);
			most = step > most ? step : most;
		}
		to = now[i - 1];
	}
	if (from == PULSE_MISSING || to == PULSE_MISSING || from == 0 ||
	    apart(from, to) <= 2 * most)
		return;
	for (unsigned i = 0; i < SPAN; i++) {
		if (past.light[i] != PULSE_MISSING) {
			uint32_t light = past.light[i] * to / from;

			past.light[i] = light < PULSE_MISSING ? light : PULSE_MISSING - 1;
		}
	}
}

/* How much the arm shakes in a second of samples, in mg squared */
static uint32_t shaking(const struct motion_sample *m)
{
	int32_t x = 0, y = 0, z = 0;
	uint64_t sum = 0;

	for (unsigned i = 0; i < PULSE_HZ; i++) {
		x += m[i].x;
		y += m[i].y;
		z += m[i].z;
	}
	for (unsigned i = 0; i < PULSE_HZ; i++)
		sum += power(m[i].x - x / (int)PULSE_HZ, m[i].y - y / (int)PULSE_HZ) +
		       power(m[i].z - z / (int)PULSE_HZ, 0);
	return (uint32_t)(sum / PULSE_HZ);
}

/* Add a second. False if there is no light in it, and then none of before counts either */
static bool take(const struct pulse_second *s)
{
	struct motion_sample *moved = &past.moved[SPAN - PULSE_HZ];
	unsigned readings = 0;

	memmove(past.moved, &past.moved[PULSE_HZ], sizeof(past.moved) - PULSE_HZ * sizeof(*moved));
	for (unsigned i = 0; i < PULSE_HZ; i++) {
		const struct motion_sample *m = &s->motion[2 * i];

		moved[i].x = (int16_t)((m[0].x + m[1].x) / 2);
		moved[i].y = (int16_t)((m[0].y + m[1].y) / 2);
		moved[i].z = (int16_t)((m[0].z + m[1].z) / 2);
		readings += s->light[i] != PULSE_MISSING;
	}
	memmove(past.shook, &past.shook[1], sizeof(past.shook) - sizeof(past.shook[0]));
	past.shook[SECONDS - 1] = shaking(moved);
	past.felt += past.felt < SECONDS;
	if (readings < READINGS) {
		past.lit = 0;
		return false;
	}
	if (past.lit > 0)
		follow_lamp(s->light);
	memmove(past.light, &past.light[PULSE_HZ], sizeof(past.light) - sizeof(s->light));
	memcpy(&past.light[SPAN - PULSE_HZ], s->light, sizeof(s->light));
	past.lit += past.lit < SECONDS;
	return true;
}

/*
 * The change from each of the last count readings to the next, of the light itself, ALL for all of
 * it. It is the same whatever the lamp's strength and the skin's colour are, and slow drift is
 * small in it. A single missing reading is put on the curve through the two to each side of it,
 * more of them on a line.
 */
static void find_changes(unsigned count)
{
	const uint16_t *light = &past.light[SPAN - count];
	int64_t sum = 0;
	int32_t mean;
	unsigned last = count;

	/* In sixteenths of a count */
	for (unsigned i = 0; i < count; i++) {
		if (light[i] == PULSE_MISSING)
			continue;
		change[i] = light[i] * 16;
		if (last == count) {
			for (unsigned j = 0; j < i; j++)
				change[j] = change[i];
		} else if (i - last == 2 && last > 0 && i + 1 < count &&
			   light[last - 1] != PULSE_MISSING && light[i + 1] != PULSE_MISSING) {
			change[last + 1] =
				9 * (light[last] + light[i]) - light[last - 1] - light[i + 1];
		} else {
			for (unsigned j = last + 1; j < i; j++)
				change[j] = change[last] + (change[i] - change[last]) *
								   (int)(j - last) /
								   (int)(i - last);
		}
		last = i;
	}
	for (unsigned j = last + 1; j < count; j++)
		change[j] = change[last];
	for (unsigned i = count - 1; i > 0; i--) {
		int32_t both = change[i] + change[i - 1];

		change[i] -= change[i - 1];
		change[i] = both > 0 ?
				    (int32_t)((int64_t)change[i] * (UINT32_MAX / (uint32_t)both) >>
					      10) :
				    0;
		sum += change[i];
	}
	mean = (int32_t)(sum / (int32_t)(count - 1));
	change[0] = mean;
	for (unsigned i = 0; i < count; i++)
		change[i] -= mean;
}

/*
 * Over two readings in place of one. What a sensor makes up by itself is as fast as it is read, and
 * no pulse is. Where the pulse is weak, as with an arm's that moves the light by a thousandth, most
 * of the change from one reading to the next is that, and no rhythm would explain much of it.
 */
static void even_out(unsigned count)
{
	for (unsigned i = count - 1; i > 0; i--)
		change[i] = (change[i] + change[i - 1]) / 2;
}

/* Puts the changes since the last loud second first if there are enough of them, and gives how many
 * of the count there are to look at */
static unsigned leave_out_before(unsigned count)
{
	const unsigned seconds = count / PULSE_HZ;
	uint64_t of[SECONDS] = { 0 }, least = UINT64_MAX, next = UINT64_MAX;
	unsigned still = 0;

	for (unsigned i = 0; i < count; i++)
		of[i / PULSE_HZ] += (uint64_t)((int64_t)change[i] * change[i]);
	for (unsigned i = 0; i < seconds; i++) {
		if (of[i] < least) {
			next = least;
			least = of[i];
		} else if (of[i] < next) {
			next = of[i];
		}
	}
	while (still < seconds && of[seconds - 1 - still] <= next * RESTLESS)
		still++;
	if (still < SINCE || still == seconds)
		return count;
	memmove(change, &change[count - still * PULSE_HZ], still * PULSE_HZ * sizeof(change[0]));
	return still * PULSE_HZ;
}

/*
 * An arm that turns a little lets the light drift for seconds, by many times what a pulse moves it.
 * So of each change the mean of those around it is left out, of as many to each side as there are.
 */
static void leave_out_drift(unsigned count)
{
	int32_t sum = 0;

	/* None is above 1 << 23, so there is room for the sum of SPAN of them */
	for (unsigned i = 0; i < count; i++) {
		sum += change[i];
		work.upto[i] = sum;
	}
	for (unsigned i = 0; i < count; i++) {
		unsigned reach = i < count - 1 - i ? i : count - 1 - i;

		sum = work.upto[i + reach] - (i > reach ? work.upto[i - reach - 1] : 0);
		change[i] -= sum / (int32_t)(2 * reach + 1);
	}
}

/* Keeps the newest of the count changes, as much as each weighs, for rate_now() */
static void keep_newest(unsigned count)
{
	const unsigned n = count < NEWEST ? count : NEWEST, rise = n * RISE / 100;
	uint32_t high = 0;
	unsigned up;

	for (unsigned i = 0; i < n; i++) {
		uint32_t w = i < rise ? sine((2 * i + 1) * (POINTS / 4) / rise) :
					sine((2 * (n - i) - 1) * (POINTS / 4) / (n - rise));
		int32_t of = change[count - n + i];

		newest[i] = (int32_t)((int64_t)of * (int32_t)(w * w / ONE) >> 15);
		high |= (uint32_t)(newest[i] < 0 ? -newest[i] : newest[i]);
	}
	/* As large as there is room for in strength_of(), and no smaller than they are */
	up = high != 0 ? (unsigned)__builtin_clz(high) : 32;
	up = up > 32 - 20 ? up - (32 - 20) : 0;
	for (unsigned i = 0; i < n; i++)
		newest[i] = newest[i] * (1 << up) / 4;
	newer = (uint8_t)n;
}

/* By how many bits to shift something to have it below 1 << bits */
static unsigned excess(uint64_t value, unsigned bits)
{
	unsigned has = value != 0 ? 64 - (unsigned)__builtin_clzll(value) : 0;

	return has > bits ? has - bits : 0;
}

/* Of n numbers the one that so many are below, to a 128th of it */
static uint32_t nth(const uint32_t *number, unsigned n, unsigned below)
{
	uint8_t bits[33] = { 0 };
	unsigned has = 0, before = 0;
	uint32_t found;

	for (unsigned i = 0; i < n; i++)
		bits[number[i] != 0 ? 32 - __builtin_clz(number[i]) : 0]++;
	while (before + bits[has] <= below)
		before += bits[has++];
	found = has != 0 ? 1U << (has - 1) : 0;
	for (uint32_t step = found / 2, left = 7; step != 0 && left > 0; step /= 2, left--) {
		unsigned under = 0;

		for (unsigned i = 0; i < n; i++)
			under += number[i] < found + step;
		if (under <= below)
			found += step;
	}
	return found;
}

/* The loud ones of the last count changes weigh less */
static void leave_out_loud(unsigned count)
{
	uint32_t high = 0, sum = 0, limit;
	uint64_t all = 0, squares = 0;
	unsigned shift;

	for (unsigned i = 0; i < count; i++)
		high |= (uint32_t)(change[i] < 0 ? -change[i] : change[i]);
	/* The sum of all BESIDE a reading is to be below 1 << 32 */
	shift = excess(high, 13);
	for (unsigned i = 0; i < count + BESIDE; i++) {
		if (i < count)
			sum += power(change[i] >> shift, 0);
		if (i > 2 * BESIDE)
			sum -= power(change[i - 2 * BESIDE - 1] >> shift, 0);
		if (i >= BESIDE) {
			unsigned first = i > 2 * BESIDE ? i - 2 * BESIDE : 0;

			work.loud[i - BESIDE] = sum / ((i < count ? i + 1 : count) - first);
		}
	}
	limit = nth(work.loud, count, count * QUIETER / 100) / 8 * LOUDER / 10 * 8;
	calm = 0;
	for (unsigned i = 0; i < count; i++) {
		uint32_t left = 256;

		if (work.loud[i] > limit) {
			unsigned down = excess(work.loud[i], 17);

			weight[i] = (int16_t)((uint32_t)weight[i] * (limit >> down) /
					      (work.loud[i] >> down));
			left = left * (limit >> down) / (work.loud[i] >> down);
		}
		calm += i + newer >= count ? (uint16_t)left : 0;
		all += (uint32_t)weight[i];
		squares += (uint32_t)(weight[i] * weight[i]);
	}
	/* Without loud ones the square of their sum is two thirds of count times their squares' */
	heard = squares != 0 ? (uint32_t)(all * all * 3 * 32768 / (squares * count)) : 65536;
	heard = heard < 65536 ? heard : 65536;
}

/*
 * Two at a time go into a transform, one in place of what is real and one of what is imaginary.
 * This is the power of line k of each of them, with so many bits less of its root.
 */
static uint32_t first_of(const struct line *x, unsigned k, unsigned shift)
{
	const struct line *a = &x[k], *b = &x[(POINTS - k) % POINTS];
	int32_t re = (a->re + b->re) >> 1 >> shift, im = (a->im - b->im) >> 1 >> shift;

	return (uint32_t)(re * re) + (uint32_t)(im * im);
}

static uint32_t second_of(const struct line *x, unsigned k, unsigned shift)
{
	const struct line *a = &x[k], *b = &x[(POINTS - k) % POINTS];
	int32_t re = (a->im + b->im) >> 1 >> shift, im = (b->re - a->re) >> 1 >> shift;

	return (uint32_t)(re * re) + (uint32_t)(im * im);
}

/* How much of a noise that is the same at each speed is left in line k of the change, of ONE: the
 * square of the sine that the difference and the mean of two readings are together */
static uint32_t left_in(unsigned k)
{
	uint32_t s = (uint32_t)quarter[k <= POINTS / 4 ? k : POINTS / 2 - k];

	return s * s / ONE;
}

/* The mean strength of the sensor's noise in a line that all of it is left in */
static uint32_t find_noise(const struct line *x, unsigned shift)
{
	/* Not in use yet. The one in the middle is not moved by a lamp's flicker, which has a line
	 * or two. Of the strengths of noise, the mean is 13 ninths of it */
	uint32_t *of = moves, middle;

	_Static_assert(FASTEST - FASTER < LINES, "room for them");
	for (unsigned k = FASTER; k <= FASTEST; k++) {
		uint32_t line = first_of(x, k, shift), left = left_in(k);

		if (line >= 1U << 17)
			line = line / left < UINT32_MAX / ONE ? line / left * ONE : UINT32_MAX;
		else
			line = line * ONE / left;
		of[k - FASTER] = line;
	}
	middle = nth(of, FASTEST - FASTER + 1, (FASTEST - FASTER + 1) / 2);
	return middle < UINT32_MAX / 13 ? middle * 13 / 9 : UINT32_MAX / 9;
}

/* share[] and moves[] of the last count readings. Returns how much the arm shakes, in mg squared */
static uint32_t find_lines(unsigned count)
{
	const struct motion_sample *moved = &past.moved[SPAN - count];
	struct line *x = work.line;
	uint64_t light = 0, shakes = 0, squares = 0, of;
	int32_t mean[3] = { 0 };
	uint32_t high = 0, per, noise;
	unsigned shift, up;

	for (unsigned i = 0; i < count; i++) {
		mean[0] += moved[i].x;
		mean[1] += moved[i].y;
		mean[2] += moved[i].z;
		change[i] = (int32_t)(((int64_t)change[i] * weight[i]) >> 15);
		high |= (uint32_t)(change[i] < 0 ? -change[i] : change[i]);
	}
	for (unsigned a = 0; a < 3; a++)
		mean[a] /= (int32_t)count;

	/* The light is made as large as there is room for in the transform, 1 << 24 */
	up = 24 - excess(high, 0);
	for (unsigned i = 0, at = 0; i < POINTS / 2; i++, at = next_place(at)) {
		int32_t m;

		if (i >= count) {
			x[at] = (struct line){ 0 };
			continue;
		}
		m = moved[i].x - mean[0];
		x[at].re = change[i] * (1 << up);
		x[at].im = m * (weight[i] / 32);
		light += power(x[at].re, 0);
		squares += power(weight[i], 0);
		shakes += power(m, 0) + power(moved[i].y - mean[1], moved[i].z - mean[2]);
	}
	transform(x);

	/* The sum of all lines is below 1 << 30 * POINTS / 2 / count with this */
	light = light * count / (SCALE * SCALE);
	shift = (excess(light, 30) + 1) / 2;
	noise = find_noise(x, shift);
	/* As much of it as the sensor can make up, with the factors that the lines have */
	of = squares / ONE * LOUDEST * LOUDEST / ONE;
	shift += SCALE_BITS;
	of = up > shift ? of << 2 * (up - shift) : of >> 2 * (shift - up);
	shift -= SCALE_BITS;
	noise = noise < of ? noise : (uint32_t)of;
	light = 0;
	for (unsigned k = 1; k < POINTS / 2; k++)
		light += first_of(x, k, shift);
	/* All that there is of the noise is this. There may be less in the light by chance */
	of = (uint64_t)noise * (POINTS / 4);
	light = (light > of ? light - of : 0) + of * (100 - OWN) / 100;
	/* A rhythm alone in the light has a line of a third of this, and that is all of it. It is
	 * more where not all of them are heard */
	light = light * count / (POINTS / 2) * heard / 65536;
	light = light != 0 ? (3ULL * 65536 << 32) / light : 0;
	per = light < UINT32_MAX ? (uint32_t)light : UINT32_MAX;
	for (unsigned k = 0; k < LINES; k++) {
		uint32_t line = first_of(x, k, shift);

		of = (uint64_t)noise * ABOVE * left_in(k) / ONE;
		of = line > of ? (line - of) * per >> 32 : 0;
		share[k] = of < 65535 ? (uint32_t)of : 65535;
	}
	/* One alone in the movement has 8 * count times what it shakes, and nothing has more
	 * than three times that. It is to be below 1 << 24 */
	shift = (excess(24 * count * shakes, 24) + 1) / 2;
	for (unsigned k = 0; k < LINES; k++)
		moves[k] = second_of(x, k, shift);

	for (unsigned i = 0, at = 0; i < POINTS / 2; i++, at = next_place(at)) {
		x[at] = (struct line){ 0 };
		if (i < count) {
			x[at].re = (moved[i].y - mean[1]) * (weight[i] / 32);
			x[at].im = (moved[i].z - mean[2]) * (weight[i] / 32);
		}
	}
	transform(x);
	for (unsigned k = 0; k < LINES; k++) {
		const struct line *a = &x[k], *b = &x[(POINTS - k) % POINTS];

		/* Both of them */
		moves[k] +=
			(uint32_t)((power(a->re, a->im) + power(b->re, b->im)) >> 1 >> 2 * shift);
	}
	return (uint32_t)(shakes / count);
}

/* What movement takes of a line of the light, of ONE, where it is as strong as x and top at most */
static uint32_t taken(uint32_t x, uint32_t top, unsigned shift)
{
	uint32_t of = x >> shift, all = of + (top >> shift) / WEAK, part;

	part = all != 0 ? of * (ONE * STRONG / 100) / all : 0;
	return part < ONE ? part : ONE;
}

/* A line between two, at so many 256ths. None is above 1 << 24 */
static uint32_t between(const uint32_t *line, uint32_t at)
{
	uint32_t k = at / 256, part = at % 256;

	return (line[k] * (256 - part) + line[k + 1] * part) / 256;
}

/* Where a rate is among the lines, in 256ths of one */
static uint32_t line_of(uint32_t bpm)
{
	return bpm * (POINTS * 256) / (60 * PULSE_HZ);
}

/* How far a line is from the nearest multiple of the swing of an arm, all in 256ths of a line */
static uint32_t beside(uint32_t line, uint32_t swing)
{
	uint32_t near = (line + swing / 2) / swing * swing;

	near = near < swing ? swing : near;
	return line > near ? line - near : near - line;
}

/* Nothing of what is so strong in line k of the light is in the lines beside it */
static void leave_out_flanks(unsigned count, unsigned k, uint32_t strong)
{
	for (unsigned i = k - WIDTH; i <= k + WIDTH && i < LINES; i++) {
		unsigned off = (i < k ? k - i : i - k) * count / SPAN;
		uint32_t of = off < sizeof(flank) ? strong / 256 * flank[off] : 0;
		uint32_t own = share[i] > of ? share[i] - of : 0;

		kept[i] = kept[i] < own ? kept[i] : own;
	}
}

/* kept[]: what of the light is not the movement's too, which moves[] is used up for. count is
 * that of the readings, and shakes is from find_lines() */
static void leave_out_movement(unsigned count, uint32_t shakes)
{
	const unsigned first = line_of(PULSE_BPM_MIN) / 256 - 2;
	const unsigned last = line_of(PULSE_BPM_MAX) / 256 + 1;
	const unsigned slowest = (line_of(PULSE_BPM_MIN) + 128) / 256;
	uint32_t active = (uint32_t)((uint64_t)shakes * ONE / (shakes + QUIET * QUIET));
	uint64_t all = 0, line = 0;
	uint32_t top = 0, jerk = 0, walk, swing;
	unsigned at = first, shift, jerk_shift;

	for (unsigned k = 1; k < LINES; k++) {
		all += moves[k];
		if (k < first)
			continue;
		if (moves[k] > top)
			top = moves[k];
		if (k <= last && moves[k] > moves[at])
			at = k;
		/* A shock is short and weak in the long run, and shakes the light all the same */
		if (moves[k] / 128 * (k * k) > jerk)
			jerk = moves[k] / 128 * (k * k);
	}
	shift = excess(top, 16);
	jerk_shift = excess(jerk, 16);

	/* The strongest rhythm, where exactly it is, and how much of a rhythm it is */
	for (unsigned k = at - WIDTH - 1; k <= at + WIDTH + 1; k++)
		line += moves[k];
	line = all != 0 ? line * 100 / all : 0;
	walk = line <= RHYTHM_MIN ? 0 :
	       line >= RHYTHM_MAX ? ONE :
				    (uint32_t)(line - RHYTHM_MIN) * ONE / (RHYTHM_MAX - RHYTHM_MIN);
	swing = at * 256;
	if (moves[at - 1] < moves[at] && moves[at + 1] < moves[at]) {
		int64_t down = (int64_t)moves[at - 1] - moves[at],
			up = (int64_t)moves[at + 1] - moves[at];

		swing = (uint32_t)((int64_t)swing + (down - up) * 128 / (down + up));
	}
	if (swing >= line_of(STEPS))
		swing /= 2;

	for (unsigned k = 0; k < LINES; k++) {
		uint32_t off = beside(k * 256, swing), part, of;

		part = taken(moves[k], top, shift);
		of = taken(moves[k] / 128 * (k * k), jerk, jerk_shift);
		part = of > part ? of : part;
		if (k >= first && off <= WIDTH * 256) {
			/* As if there were the strongest line of the movement itself */
			of = taken(between(moves, at * 256 + off), top, shift) * (walk / 128) / 256;
			part = of > part ? of : part;
		}
		part = part * (active / 128) / 256;
		kept[k] = (uint32_t)((uint64_t)share[k] * (ONE - part) / ONE);
	}

	/* A strong rhythm shows in the lines beside its own too, and that is no pulse: of a
	 * walk, and of something slower than any heart */
	for (unsigned k = slowest - WIDTH; k < LINES; k++) {
		if (k < slowest)
			moves[k] = share[k] > share[slowest] ? share[k] : 0;
		else if (beside(k * 256, swing) <= 256)
			moves[k] = (share[k] - kept[k]) / 256 * (walk / 128);
		else
			moves[k] = 0;
	}
	for (unsigned k = slowest - WIDTH; k < LINES; k++) {
		if (moves[k] != 0)
			leave_out_flanks(count, k, moves[k]);
	}
}

/* What is left of p if something slower of strength slow may be what it is a harmonic of */
static uint32_t less(uint32_t p, uint32_t slow, unsigned times)
{
	uint32_t own = times * p, most = own > slow ? own : slow;
	unsigned shift = excess(most, 11);

	own >>= shift;
	slow >>= shift;
	return own != 0 ? p * (own * own * 512 / (own * own + slow * slow)) / 512 : 0;
}

/* How much of all change in the light a pulse of that rate explains, in 1 / 65536 */
static uint32_t explained(uint32_t bpm)
{
	uint32_t at = line_of(bpm), whole = between(share, at);
	uint32_t first = between(kept, at), second = between(kept, 2 * at), counts = 1000;

	/* The change is that of the light, in which what is slower counts for more */
	first = less(first, 4 * between(bpm < 2 * PULSE_BPM_MIN ? share : kept, at / 2), HALF);
	if (bpm < 3 * PULSE_BPM_MIN)
		first = less(first, 9 * between(share, at / 3), THIRD);
	/* All of the second one, as far as the first is hidden and there is no other to go by. Else
	 * twice the rate would be more likely than the rate */
	if (whole != 0)
		counts -= (1000 - HARMONIC) * first / whole;
	second = second < TIMES * whole ? second : TIMES * whole;
	return first + second * counts / 1000;
}

/* What is believed of a rate that nothing is known of */
static uint32_t usual(unsigned bpm)
{
	const uint32_t up = USUAL - PULSE_BPM_MIN + 1, down = PULSE_BPM_MAX - USUAL + 1;
	uint32_t high = bpm <= USUAL ? (bpm - PULSE_BPM_MIN + 1) * ONE / up :
				       (PULSE_BPM_MAX - bpm + 1) * ONE / down;

	/* A triangle, as high as its base is half as wide */
	return (uint32_t)((uint64_t)high * (BELIEF / ONE) * 2 / (RATES + 1));
}

/* A second later: what is believed spreads, and then counts as much as the light speaks for it */
static void believe(bool seen)
{
	/* Spreading makes more of it, by (ONE + SPREAD) / (ONE - SPREAD). In 1 / 65536 of
	 * usual() */
	const uint32_t given =
		(uint32_t)(65536ULL * GIVEN * (ONE + SPREAD) / ((1000 - GIVEN) * (ONE - SPREAD)));
	const uint32_t power_of = (past.first ? FIRST : 1) * 3 * heard;
	const uint32_t times = power_of / 65536, part = power_of % 65536;
	uint64_t sum = 0, scale;
	uint32_t flow = 0;
	unsigned shift;

	for (unsigned i = 0; i < RATES; i++) {
		flow = (uint32_t)((uint64_t)flow * SPREAD / ONE) + belief[i];
		work.likely[i] = flow;
	}
	flow = 0;
	for (unsigned i = RATES; i-- > 0;) {
		work.likely[i] += flow;
		flow = (uint32_t)((uint64_t)(flow + belief[i]) * SPREAD / ONE);
	}
	for (unsigned i = 0; i < RATES; i++) {
		uint32_t q = seen ? explained(PULSE_BPM_MIN + i) : 0, rest;
		uint64_t gain;

		q = q > CHANCE * 65536 / 1000 ? q - CHANCE * 65536 / 1000 : 0;
		q = q < CERTAIN * 65536 / 1000 ? q : CERTAIN * 65536 / 1000;
		/*
		 * By the third power of what is left unexplained, as noise would leave it,
		 * with a part of the readings' number for a power, as each second is looked at
		 * eight times. With less of it if not all of them are heard. Between two powers it
		 * is on a line. What is likely has room for 1 << 31
		 */
		rest = UINT32_MAX / (65535 - q);
		gain = 65536 + ((uint64_t)(rest - 65536) * part >> 16);
		for (unsigned n = 0; n < times && gain < 1U << 31; n++)
			gain = gain * rest >> 16;
		gain = gain < 1U << 31 ? gain : 1U << 31;
		work.likely[i] =
			(work.likely[i] + ((uint64_t)usual(PULSE_BPM_MIN + i) * given >> 16)) *
			(gain >> 4);
		sum += work.likely[i];
	}
	past.first = past.first && !seen;
	shift = excess(sum, 32);
	scale = (1ULL << 63) / (sum >> shift);
	for (unsigned i = 0; i < RATES; i++)
		belief[i] = (uint32_t)((work.likely[i] >> shift) * scale >> 39);
}

/* How strong a rhythm of so many beats a minute is in the newest light, by Goertzel's filter */
static uint64_t strength_of(uint32_t bpm)
{
	/* Twice the cosine of the turn from one reading to the next, in 1 / (1 << 30) */
	const uint32_t at = line_of(bpm) * 2, i = at / 512, part = at % 512;
	const int32_t a = i <= POINTS / 4 ? quarter[POINTS / 4 - i] : -quarter[i - POINTS / 4];
	const int32_t b = i < POINTS / 4 ? quarter[POINTS / 4 - i - 1] :
					   -quarter[i + 1 - POINTS / 4];
	const int32_t twice = (a * (int32_t)(512 - part) + b * (int32_t)part) * 128;
	int32_t one = 0, two = 0;

	_Static_assert(NEWEST % 2 == 0 && ENOUGH * PULSE_HZ % 2 == 0, "two at a time");
	for (unsigned n = 0; n < newer; n += 2) {
		two = newest[n] + (int32_t)((int64_t)twice * one >> 32) * 4 - two;
		one = newest[n + 1] + (int32_t)((int64_t)twice * two >> 32) * 4 - one;
	}
	return power(one, two) - (uint64_t)(((int64_t)twice * one >> 30) * two);
}

/* The rate of now, if the one that is believed is this */
static uint8_t rate_now(uint32_t bpm)
{
	/* How likely the heart is so much further since, of 256: a bell with 8 to its shoulder */
	static const uint8_t likely[ASIDE / STEP + 1] = { 255, 248, 226, 193, 155, 117, 83, 55 };
	uint64_t of[ASIDE / STEP * 2 + 1];
	unsigned best = 0, shift;
	int32_t off;

	for (unsigned i = 0; i < sizeof(of) / sizeof(of[0]); i++) {
		uint32_t rate = bpm + i * STEP - ASIDE;
		unsigned far = i < ASIDE / STEP ? ASIDE / STEP - i : i - ASIDE / STEP;

		/* The harmonic helps, and is not as sure to be the pulse's */
		of[i] = (strength_of(rate) + strength_of(2 * rate) / 2) * likely[far];
		best = of[i] > of[best] ? i : best;
	}
	off = (int32_t)(best * STEP) - (int32_t)ASIDE;
	if (best > 0 && best < ASIDE / STEP * 2) {
		/* Where the top is of the curve through the three, in 256ths */
		int32_t low, top, high, round;

		shift = excess(of[best], 20);
		low = (int32_t)(of[best - 1] >> shift);
		top = (int32_t)(of[best] >> shift);
		high = (int32_t)(of[best + 1] >> shift);
		round = 2 * top - low - high;
		if (round > 0)
			off += ((high - low) * (int32_t)(STEP * 128) / round + 128) >> 8;
	}
	off += (int32_t)bpm;
	off = off < (int32_t)PULSE_BPM_MIN ? (int32_t)PULSE_BPM_MIN : off;
	return (uint8_t)(off < (int32_t)PULSE_BPM_MAX ? off : (int32_t)PULSE_BPM_MAX);
}

static bool is_moving(void)
{
	uint64_t sum = 0;

	for (unsigned i = 0; i < SECONDS; i++)
		sum += past.shook[i];
	return sum >= (uint64_t)MOVING * MOVING * past.felt;
}

/*
 * How often a rate was within 5 beats a minute of the heart when so many percent of what was
 * believed were. It was counted with people of public recordings, and taken from what they did when
 * it was least often right.
 */
static uint8_t confidence(uint32_t percent)
{
	static const uint8_t believed[] = { 0, 20, 35, 50, 60, 70, 80, 90, 95, 100 };
	static const uint8_t right[] = { 0, 20, 50, 70, 78, 85, 91, 95, 98, 99 };
	unsigned i = 1;

	while (percent > believed[i])
		i++;
	return (uint8_t)(right[i - 1] + (percent - believed[i - 1]) * (right[i] - right[i - 1]) /
						(believed[i] - believed[i - 1]));
}

/* Nothing is known of the rate */
static void forget(void)
{
	for (unsigned i = 0; i < RATES; i++)
		belief[i] = usual(PULSE_BPM_MIN + i);
	past.unseen = HOLD + 1;
	past.faint = 0;
	past.first = true;
}

void pulse_begin(void)
{
	memset(&past, 0, sizeof(past));
	memset(past.light, 0xff, sizeof(past.light));
	forget();
	past.begun = true;
}

struct pulse_rate pulse_feed(const struct pulse_second *s)
{
	struct pulse_rate rate = { 0 };
	unsigned best = 0;
	uint32_t near = 0, most = 0;
	uint64_t sum = 0;
	bool seen;

	if (!past.begun)
		pulse_begin();
	seen = take(s) && past.lit >= ENOUGH;
	rate.moving = is_moving();
	if (seen) {
		unsigned count = past.lit * PULSE_HZ;

		find_changes(count);
		count = leave_out_before(count);
		find_weights(count);
		even_out(count);
		leave_out_drift(count);
		keep_newest(count);
		leave_out_loud(count);
		leave_out_movement(count, find_lines(count));
	}
	believe(seen);

	/* The likeliest rate, the mean of those within 5 beats a minute, and what is seen of
	 * them */
	for (unsigned i = 1; i < RATES; i++)
		best = belief[i] > belief[best] ? i : best;
	for (unsigned i = best > 5 ? best - 5 : 0; i <= best + 5 && i < RATES; i++) {
		uint32_t q = seen ? explained(PULSE_BPM_MIN + i) : 0;

		near += belief[i];
		sum += (uint64_t)belief[i] * i;
		most = q > most ? q : most;
	}
	if (most >= SEEN * 65536 / 1000)
		past.unseen = 0;
	else if (past.unseen <= HOLD)
		past.unseen++;
	past.faint = most >= CLEAR * 65536 / 1000 ? 0 : past.faint + 1;
	if (past.faint > MEMORY)
		forget();
	if (!seen)
		past.unseen = HOLD + 1;
	if (past.unseen > HOLD || near == 0)
		return rate;
	rate.bpm = (uint8_t)(PULSE_BPM_MIN + (sum + near / 2) / near);
	if (past.unseen == 0 && calm * 100U >= CALM * 256 * newer)
		rate.bpm = rate_now(rate.bpm);
	rate.confidence = confidence((uint32_t)((uint64_t)near * 100 / BELIEF));
	return rate;
}
