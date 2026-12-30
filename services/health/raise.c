// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Judge a turn of the dial toward the wearer by the whole turn, from gravity alone.
 *
 * The reasons for the numbers are in docs/architecture/services.md. This runs for each sample of
 * a stream that never ends while the watch is worn, so angles are only compared, by their cosines
 * and in integers.
 */
#include "health/raise.h"

#define ONE	 (1 << 14)
#define COS(q14) ((q14) * ONE) /* what the product of two directions is compared with */

/* The ways from the dial to the eyes lie on an arc, from its normal toward 6 o'clock. Who looks
 * down at the dial has them at 35 degrees, who looks ahead over a table at 65.
 */
static const struct raise_up eyes_above = { .y = -9397, .z = 13421 };
static const struct raise_up eyes_ahead = { .y = -14849, .z = 6924 };

/* The dial is in view */
#define VIEW	     COS(11585) /* up to 45 degrees from the eyes above */
#define VIEW_NEAR    COS(9397) /* not far from it: up to 55 */
#define VIEW_RESTED  COS(13741) /* 33 after a long rest */
#define AHEAD_RESTED COS(15826) /* or 15 from the eyes ahead */
#define PITCHED	     4240 /* with its 12 o'clock side up by 15 */

/* The arm has turned it there */
#define TURNED	  COS(14189) /* by 30 degrees or more */
#define SEEN_MORE COS(2458) /* and from above it looks larger by 0.15 of its size */
#define LIFTED	  COS(6554) /* or from ahead by 0.4 */
#define ORIGINS	  12 /* poses to turn from, the last second of them */
#define SLOW	  COS(16026) /* 12 degrees in 60 ms */

/* It is undone */
#define LEFT  COS(14849) /* 25 degrees away from the highest pose of the look */
#define BACK  COS(14849) /* and as near to the one before the raise */
#define UP    8923 /* or the 12 o'clock side was up by 33 */
#define LEVEL 2280 /* and is by less than 8 */

/* The same on the way, to announce it */
#define BEGUN	     COS(15396) /* 20 */
#define BEGUN_MORE   COS(1638) /* 0.1 */
#define BEGUN_LIFTED COS(4096) /* 0.25 */

/* Samples the dial has to stay */
#define STEADY	      2
#define STEADY_AGAIN  8
#define STEADY_RESTED 20
#define AGAIN_MS      5000U

/* A reading that is gravity and little else, in mg */
#define GRAVITY_MIN 750
#define GRAVITY_MAX 1250
#define FAINT	    250

/* The share of time the arm turned. It fades to 1/e in 2^13 means, 11 minutes. */
#define MEAN_MS	   (4 * MOTION_SAMPLE_MS)
#define MOVED	   COS(16322) /* 5 degrees in 320 ms */
#define MOVED_STEP 4096U
#define MOVED_FADE 13
#define MOVED_ALL  (MOVED_STEP << MOVED_FADE)
#define RESTED	   (MOVED_ALL / 100 * 12)
#define MOVED_DAY  (MOVED_ALL / 4) /* what daily life begins with */

/* The place in a ring of the entry this many back from the next one to be written. All rings are
 * reached through here: the counters wrap at 256, which every size divides, and as they are
 * promoted to int, a plain remainder would be negative after each wrap.
 */
static unsigned place(uint8_t next, unsigned back, unsigned size)
{
	return ((unsigned)next - back) % size;
}

static struct motion_sample *last_at(struct raise *r, unsigned back)
{
	return &r->last[place(r->samples, back, 4)];
}

static struct raise_up *up_at(struct raise *r, unsigned back)
{
	return &r->up[place(r->samples, back, 4)];
}

static struct motion_sample *mean_at(struct raise *r, unsigned back)
{
	return &r->mean[place(r->means, back, 4)];
}

static struct raise_up *held_at(struct raise *r, unsigned back)
{
	return &r->held[place(r->means, back, 16)];
}

static uint32_t root(uint32_t v)
{
	uint32_t r = 0;

	for (uint32_t bit = 1U << 30; bit; bit >>= 2) {
		if (v >= r + bit) {
			v -= r + bit;
			r = (r >> 1) + bit;
		} else {
			r >>= 1;
		}
	}
	return r;
}

static int32_t product(const struct raise_up *a, const struct raise_up *b)
{
	return a->x * b->x + a->y * b->y + a->z * b->z;
}

static struct motion_sample mean_of(const struct motion_sample v[4])
{
	return (struct motion_sample){
		.x = (v[0].x + v[1].x + v[2].x + v[3].x) / 4,
		.y = (v[0].y + v[1].y + v[2].y + v[3].y) / 4,
		.z = (v[0].z + v[1].z + v[2].z + v[3].z) / 4,
	};
}

/* Sets the direction, unless the reading is too faint to have one. Returns its length in mg. */
static uint32_t direction(const struct motion_sample *v, struct raise_up *up)
{
	uint32_t length =
		root((uint32_t)(v->x * v->x) + (uint32_t)(v->y * v->y) + (uint32_t)(v->z * v->z));

	if (length >= FAINT)
		*up = (struct raise_up){
			.x = v->x * ONE / (int32_t)length,
			.y = v->y * ONE / (int32_t)length,
			.z = v->z * ONE / (int32_t)length,
		};
	return length;
}

static void hold(struct raise *r, const struct raise_up *up, unsigned count)
{
	while (count--) {
		*held_at(r, 0) = *up;
		r->means++;
	}
}

/* The arm was in this pose all the time, so nothing is a turn before it leaves it. */
static void settle(struct raise *r, const struct motion_sample *mean, const struct raise_up *up)
{
	for (int i = 0; i < 4; i++)
		r->mean[i] = *mean;
	hold(r, up, 16);
}

/* The arm did not turn in this time without samples. */
static void rest(struct raise *r, uint32_t ms)
{
	uint32_t means = ms / MEAN_MS;

	for (; means >= 1024 && r->moved >> 3; means -= 1024)
		r->moved -= r->moved >> 3;
	if (means < 1024)
		r->moved -= (r->moved >> MOVED_FADE) * means;
}

/* A first sample. Whether the wearer rests is known from before lost samples, and is otherwise
 * taken to be as in daily life.
 */
static void start(struct raise *r, const struct motion_sample *s, uint32_t ms)
{
	struct raise_up up = { .z = -ONE };
	uint32_t moved = MOVED_DAY;

	if (r->started) {
		rest(r, ms - r->ms);
		moved = r->moved;
	}
	*r = (struct raise){ .moved = moved, .started = true };
	direction(s, &up);
	for (int i = 0; i < 4; i++) {
		r->last[i] = *s;
		r->up[i] = up;
	}
	settle(r, s, &up);
}

/* The stream stopped because the arm was at rest, so its pose is that of the last samples. */
static void resume(struct raise *r, uint32_t ms)
{
	const struct raise_up up = *up_at(r, 1);
	const struct motion_sample mean = mean_of(r->last);
	uint32_t means = ms / MEAN_MS;

	rest(r, ms);
	for (int i = 0; i < 4; i++)
		r->mean[i] = mean;
	hold(r, &up, means < 16 ? means : 16);
}

/* Keep the pose of the last 320 ms. Shocks and the swing of a step average out in it, so that it
 * is a pose the arm was in and not one the reading was knocked to.
 */
static void keep_pose(struct raise *r, const struct motion_sample *mean)
{
	struct raise_up up = *held_at(r, 1);
	struct motion_sample held;
	bool moved;

	*mean_at(r, 0) = *mean;
	held = mean_of(r->mean);
	direction(&held, &up);
	moved = product(&up, held_at(r, 4)) < MOVED;
	r->moved -= r->moved >> MOVED_FADE;
	if (moved)
		r->moved += MOVED_STEP;
	hold(r, &up, 1);
}

/* Note when the dial comes into view, also on a lit screen. A third time within seconds is a
 * stroke, a stride or a road, and no longer somebody who looks.
 */
static bool comes_again(struct raise *r, int32_t view)
{
	if (view < VIEW_NEAR) {
		r->in_view = false;
	} else if (view >= VIEW && !r->in_view) {
		r->in_view = true;
		r->arrived[2] = r->arrived[1];
		r->arrived[1] = r->arrived[0];
		r->arrived[0] = r->ms;
		if (r->arrivals < 3)
			r->arrivals++;
	}
	return r->arrivals == 3 && r->ms - r->arrived[2] < AGAIN_MS;
}

/* Whether the arm took back what the raise was. How high the dial got counts from the raise on. */
static bool undone(struct raise *r, const struct raise_up *up, uint32_t length)
{
	if (length < GRAVITY_MIN || length > GRAVITY_MAX)
		return false;
	if (up->y < r->top.y)
		r->top = *up;
	return product(up, &r->top) <= LEFT &&
	       (product(up, &r->from) >= BACK || (r->top.y <= -UP && up->y > -LEVEL));
}

bool raise_undone(const struct raise *r)
{
	return r->undone;
}

bool raise_forget(struct raise *r)
{
	bool pending = r->turning;

	*r = (struct raise){ 0 };
	return pending;
}

void raise_awake(struct raise *r)
{
	if (r->moved < MOVED_DAY)
		r->moved = MOVED_DAY;
}

bool raise_following(const struct raise *r)
{
	return r->turned || r->turning || r->steady;
}

enum raise_event raise_feed(struct raise *r, const struct motion_sample *s, uint32_t ms, bool dark,
			    enum motion_boundary boundary)
{
	bool pending = r->turning;
	bool turned = false;
	struct motion_sample mean;
	struct raise_up up;
	uint32_t length;
	/* How large the dial looks from above and from ahead, 1 if straight at it */
	int32_t view, ahead, before, speed;
	/* Which way the 12 o'clock side points, 30 ms ahead: below 0 it is up */
	int32_t noon;
	int32_t farthest = TURNED;
	unsigned steady = STEADY, from = 1;
	bool in_view;

	if (!r->started || boundary == MOTION_RESET) {
		start(r, s, ms);
		r->ms = ms;
		return pending ? RAISE_TURN_OVER : RAISE_NONE;
	}
	if (boundary == MOTION_RESUME)
		resume(r, ms - r->ms);
	r->ms = ms;

	*last_at(r, 0) = *s;
	mean = mean_of(r->last);
	up = *up_at(r, 1);
	length = direction(&mean, &up);
	view = product(&up, &eyes_above);
	ahead = product(&up, &eyes_ahead);
	/* 60 ms ago */
	speed = product(&up, up_at(r, 3));
	before = product(up_at(r, 3), &eyes_above);
	noon = up.y + (up.y - up_at(r, 3)->y) / 2;
	*up_at(r, 0) = up;
	if (++r->samples % 4 == 0)
		keep_pose(r, &mean);
	if (comes_again(r, view))
		steady = STEADY_AGAIN;
	in_view = view >= VIEW;
	if (r->moved < RESTED) {
		in_view = view >= VIEW_RESTED || ahead >= AHEAD_RESTED;
		steady = STEADY_RESTED;
	}
	in_view &= up.y <= -PITCHED;

	/* Once is enough, however long the screen takes to light and the arm to stop. */
	if (!dark || view < VIEW_NEAR)
		r->told = false;
	r->turned = false;
	r->undone = !dark && undone(r, &up, length);
	if (!dark) {
		/* What could be seen on a lit screen is no turn once it is dark. */
		if (view >= VIEW)
			settle(r, &mean, &up);
		r->steady = 0;
		r->turning = false;
		return pending ? RAISE_TURN_OVER : RAISE_NONE;
	}
	for (unsigned i = 1; view >= VIEW_NEAR && !r->told && i <= ORIGINS; i++) {
		const struct raise_up *pose = held_at(r, i);
		int32_t cosine = product(pose, &up);
		int32_t more, lifted;

		if (cosine > BEGUN)
			continue;
		if (cosine < farthest) {
			farthest = cosine;
			from = i;
		}
		more = view - product(pose, &eyes_above);
		/* A dial that lay in view is no less turned to eyes that look ahead. */
		lifted = ahead - product(pose, &eyes_ahead);
		r->turned |= more >= BEGUN_MORE || lifted >= BEGUN_LIFTED;
		turned |= cosine <= TURNED && (more >= SEEN_MORE || lifted >= LIFTED);
	}

	if (!in_view || speed < SLOW)
		r->steady = 0;
	else if (r->steady || (turned && length >= GRAVITY_MIN && length <= GRAVITY_MAX)) {
		if (!r->steady++)
			r->from = *held_at(r, from);
	}
	if (r->steady >= steady) {
		r->told = true;
		r->steady = 0;
		r->turned = r->turning = false;
		r->top = up;
		return RAISE_FOUND;
	}

	if (pending) {
		if (ms - r->turn_ms < RAISE_TURN_MS && (r->turned || r->steady))
			return RAISE_NONE;
		r->turning = false;
		return RAISE_TURN_OVER;
	}
	/* A dial that has to stay for long is announced when it stays, also if a turn before this
	 * one ended only now. Otherwise that would be too late, so look 30 ms ahead.
	 */
	if (steady > STEADY ? !r->steady :
			      !r->turned || view + (view - before) / 2 < VIEW || noon > -PITCHED)
		return RAISE_NONE;
	r->turning = true;
	r->turn_ms = ms;
	return RAISE_TURN;
}
