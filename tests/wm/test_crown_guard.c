// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * wm tests: the rules that tell a turn of the crown from what a press turns it
 * (wm/layer/crown_guard.c), alone and at times of the test's own. Every case runs in both
 * directions, and with the ms clock wrapping at another place each time. What comes out is compared
 * event by event, so that it is seen to come once, whole and in order.
 */
#include "harness.h"

#include "layer/crown_guard.h"

/* Well inside and well outside a time of the guard's, whatever that is set to */
#define INSIDE(ms)  ((ms) / 4)
#define OUTSIDE(ms) ((ms) * 2)

/* Two layers, which the guard only tells apart */
static const char s_page, s_menu;
#define PAGE (&s_page)
#define MENU (&s_menu)

static struct crown_guard s_guard;
static uint32_t s_now;
static int s_dir;

/* steps are given as so many times the phases, so that a sum of them shows what was summed */
#define STEPS 10

/* What came out is a turn of so many phases in the direction of the case, 0 for nothing */
static void came(bool out, const struct wm_input *ev, int phases, unsigned int line)
{
	int got = out ? ev->phases * s_dir : 0;

	if (out == (phases != 0) && got == phases &&
	    (!out || (ev->kind == WM_INPUT_CROWN_TURN && ev->steps == ev->phases * STEPS)))
		return;
	printf("  FAIL %s:%u: %d phases and %d steps, %d phases expected (direction %d, at %u)\n",
	       __FILE__, line, got, out ? ev->steps : 0, phases, s_dir, (unsigned int)s_now);
	test_failures++;
}

/* ms later the crown turns by so many phases with top on top, and want come out at once */
static void turn(uint32_t ms, int phases, const void *top, int want, unsigned int line)
{
	const struct wm_input ev = { .kind = WM_INPUT_CROWN_TURN,
				     .steps = phases * s_dir * STEPS,
				     .phases = phases * s_dir };
	struct wm_input out = { 0 };
	bool on;

	s_now += ms;
	on = crown_guard_turn(&s_guard, &ev, top, s_now, &out);
	came(on, &out, want, line);
}

/* What waits is asked for when its time is over, with top on top, and want come out */
static void due(const void *top, int want, unsigned int line)
{
	struct wm_input out = { 0 };
	int32_t wait = crown_guard_wait(&s_guard, s_now);

	if (wait <= 0) {
		printf("  FAIL %s:%u: nothing waits\n", __FILE__, line);
		test_failures++;
		return;
	}
	s_now += (uint32_t)wait - 1;
	came(crown_guard_due(&s_guard, top, s_now, &out), &out, 0, line);
	s_now++;
	came(crown_guard_due(&s_guard, top, s_now, &out), &out, want, line);
	came(crown_guard_due(&s_guard, top, s_now, &out), &out, 0, line);
	CHECK(crown_guard_wait(&s_guard, s_now) < 0);
}

/* ms later the key goes down or comes up, before anything that waits is due */
static void key(uint32_t ms, bool down)
{
	s_now += ms;
	CHECK(crown_guard_wait(&s_guard, s_now) != 0);
	crown_guard_key(&s_guard, down, s_now);
	CHECK(crown_guard_wait(&s_guard, s_now) < 0);
}

static void press(uint32_t ms)
{
	s_now += ms;
	crown_guard_press(&s_guard, s_now);
	CHECK(crown_guard_wait(&s_guard, s_now) < 0);
}

static void rested(void)
{
	s_now += OUTSIDE(CROWN_REST_MS) + OUTSIDE(CROWN_RELEASE_MS);
	CHECK(crown_guard_wait(&s_guard, s_now) < 0);
}

#define TURN(ms, phases, want)	       turn(ms, phases, PAGE, want, __LINE__)
#define TURN_ON(ms, phases, top, want) turn(ms, phases, top, want, __LINE__)
#define DUE(want)		       due(PAGE, want, __LINE__)
#define DUE_ON(top, want)	       due(top, want, __LINE__)

/* From rest: held, and then whole, late or at once */
static void from_rest(void)
{
	/* One contact, two, and three right after each other come as one, no sooner than after the
	 * wait */
	for (int n = 1; n < WM_CROWN_DETENT; n++) {
		TURN(0, 1, 0);
		for (int i = 1; i < n; i++)
			TURN(INSIDE(CROWN_ON_MS), 1, 0);
		DUE(n);
		rested();
	}
	/* The wait counts from the first contact, and does not begin again with each */
	TURN(0, 1, 0);
	TURN(CROWN_ON_MS - 1, 1, 0);
	CHECK_EQ(crown_guard_wait(&s_guard, s_now), CROWN_HOLD_MS - CROWN_ON_MS + 1);
	DUE(2);
	rested();
	/* The fourth contact makes it a detent, and takes the others along at once */
	TURN(0, 1, 0);
	TURN(1, 1, 0);
	TURN(1, 1, 0);
	TURN(1, 1, 4);
	CHECK(crown_guard_wait(&s_guard, s_now) < 0);
	rested();
	/* So does a poll that brings more than one of them */
	TURN(0, 3, 0);
	TURN(1, 3, 6);
	rested();
	TURN(0, 4, 4);
	rested();
	TURN(0, 9, 9);
	rested();
	/* A contact that comes before anyone has asked for what is due takes it along */
	TURN(0, 1, 0);
	TURN(OUTSIDE(CROWN_HOLD_MS), 1, 2);
	TURN(1, 1, 1);
	rested();
}

/* Contacts that keep coming the same way are a turn, and wait no longer */
static void goes_on(void)
{
	TURN(0, 1, 0);
	TURN(CROWN_ON_MS, 1, 2);
	CHECK(crown_guard_wait(&s_guard, s_now) < 0);
	TURN(1, 1, 1);
	TURN(CROWN_REST_MS - 1, 1, 1);
	rested();
	/* It counts from the first of them on */
	TURN(0, 1, 0);
	TURN(CROWN_ON_MS - 1, 1, 0);
	TURN(1, 1, 3);
	rested();
	/* One that goes back does not, until it is the other way */
	TURN(0, 3, 0);
	TURN(CROWN_ON_MS, -1, 0);
	TURN(1, -1, 0);
	DUE(1);
	rested();
	TURN(0, 2, 0);
	TURN(CROWN_ON_MS, -1, 0);
	TURN(1, 1, 2);
	rested();
}

/* Back while held: what is left goes on, and nothing if nothing is left */
static void reversed(void)
{
	TURN(0, 1, 0);
	TURN(1, -1, 0);
	/* That was no turn: nothing waits, and the next contact is a first one, however late */
	CHECK(crown_guard_wait(&s_guard, s_now) < 0);
	TURN(CROWN_ON_MS, 1, 0);
	CHECK_EQ(crown_guard_wait(&s_guard, s_now), CROWN_HOLD_MS);
	DUE(1);
	rested();
	TURN(0, 2, 0);
	TURN(1, -1, 0);
	DUE(1);
	rested();
	TURN(0, 1, 0);
	TURN(1, -3, 0);
	DUE(-2);
	rested();
	/* A detent the other way */
	TURN(0, 3, 0);
	TURN(1, -7, -4);
	rested();
	/* Nothing left as the time is over anyway */
	TURN(0, 1, 0);
	TURN(CROWN_HOLD_MS, -1, 0);
	CHECK(crown_guard_wait(&s_guard, s_now) < 0);
	TURN(1, 1, 0);
	DUE(1);
	rested();
}

/* Once it has begun a turn is not delayed, and is not added up; a while after it the next waits */
static void turning(void)
{
	TURN(0, 4, 4);
	for (int i = 0; i < 6; i++)
		TURN(INSIDE(CROWN_REST_MS), 1, 1);
	TURN(CROWN_REST_MS - 1, 2, 2);
	TURN(INSIDE(CROWN_REST_MS), -1, -1);
	/* A turn goes on to whatever is on top */
	TURN_ON(INSIDE(CROWN_REST_MS), 1, MENU, 1);
	TURN(CROWN_REST_MS, 1, 0);
	/* After a wait the turn begins as it is let go, and the time counts from then */
	DUE(1);
	TURN(CROWN_REST_MS - 1, 1, 1);
	TURN(CROWN_REST_MS, 1, 0);
	DUE(1);
	TURN(CROWN_REST_MS, 1, 0);
	DUE(1);
	rested();
}

/* A press while contacts wait: they were the finger's */
static void before_a_press(void)
{
	for (int n = 1; n < WM_CROWN_DETENT; n++) {
		TURN(0, n, 0);
		key(INSIDE(CROWN_HOLD_MS), true);
		press(0);
		key(INSIDE(CROWN_HOLD_MS), false);
		rested();
		/* The press alone, of a port that says nothing of the key */
		TURN(0, n, 0);
		press(INSIDE(CROWN_HOLD_MS));
		rested();
		/* The key alone: it woke the screen */
		TURN(0, n, 0);
		key(INSIDE(CROWN_HOLD_MS), true);
		key(1, false);
		rested();
	}
	/* And nothing of them is left for the next turn */
	TURN(0, 3, 0);
	press(1);
	rested();
	TURN(0, 1, 0);
	DUE(1);
	rested();
}

/* However far the crown turns with the key down */
static void while_down(void)
{
	key(0, true);
	press(0);
	TURN(1, 1, 0);
	TURN(1, 4, 0);
	TURN(OUTSIDE(CROWN_REST_MS), 9, 0);
	/* Another press, told or not, changes nothing */
	press(1);
	TURN(1, 4, 0);
	TURN(OUTSIDE(CROWN_RELEASE_MS), 4, 0);
	key(0, false);
	rested();
	/* In a turn too */
	TURN(0, 4, 4);
	key(1, true);
	TURN(1, 1, 0);
	TURN(1, 8, 0);
	key(1, false);
	rested();
	TURN(0, 1, 0);
	DUE(1);
	rested();
}

/* After a press: less than a detent is dropped, and not kept for later */
static void after(void)
{
	TURN(1, 1, 0);
	TURN(1, -1, 0);
	TURN(1, 3, 0);
	CHECK(crown_guard_wait(&s_guard, s_now) < 0);
	/* The time is over: the next contact is the first of a turn, alone */
	s_now += CROWN_RELEASE_MS - 3;
	TURN(0, 1, 0);
	DUE(1);
	rested();
}

/* A detent is a turn, whole and at once, and goes on as one */
static void after_whole(void)
{
	TURN(1, 1, 0);
	TURN(1, 1, 0);
	TURN(1, 1, 0);
	TURN(1, 1, 4);
	TURN(1, 1, 1);
	TURN(1, -1, -1);
	rested();
}

static void after_a_press(void)
{
	press(0);
	after();
	press(0);
	after_whole();
	/* The later of the press and the release counts */
	key(0, true);
	press(0);
	key(OUTSIDE(CROWN_RELEASE_MS), false);
	after();
	key(0, true);
	key(OUTSIDE(CROWN_RELEASE_MS), false);
	after_whole();
	key(0, true);
	key(1, false);
	press(INSIDE(CROWN_RELEASE_MS));
	after();
	/* A second press begins the time and the count again */
	press(0);
	TURN(INSIDE(CROWN_RELEASE_MS), 3, 0);
	press(INSIDE(CROWN_RELEASE_MS));
	TURN(CROWN_RELEASE_MS - 1, 3, 0);
	rested();
	/* Right after a turn: what comes with the press is the press's */
	TURN(0, 8, 8);
	press(1);
	after();
	TURN(0, 8, 8);
	press(1);
	after_whole();
	/* A key that comes up without having gone down is none */
	TURN(0, 1, 0);
	crown_guard_key(&s_guard, false, s_now);
	DUE(1);
	rested();
}

/* What waits is for the layer that was on top as it began, and for no other */
static void another_layer(void)
{
	/* Another as the time is over: dropped, and that was no turn */
	TURN(0, 1, 0);
	DUE_ON(MENU, 0);
	TURN_ON(1, 1, MENU, 0);
	DUE_ON(MENU, 1);
	rested();
	/* The first one is on top again by then */
	TURN(0, 1, 0);
	DUE(1);
	rested();
	/* A contact with another on top begins the wait and the count again */
	TURN(0, 3, 0);
	TURN_ON(INSIDE(CROWN_HOLD_MS), 1, MENU, 0);
	CHECK_EQ(crown_guard_wait(&s_guard, s_now), CROWN_HOLD_MS);
	TURN_ON(1, 1, MENU, 0);
	DUE_ON(MENU, 2);
	rested();
	TURN(0, 3, 0);
	TURN_ON(1, 4, MENU, 4);
	rested();
	/* With none at all */
	TURN_ON(0, 1, NULL, 0);
	DUE_ON(NULL, 1);
	rested();
	/* Beside a press the count begins again, and the time does not */
	press(0);
	TURN(1, 3, 0);
	TURN_ON(1, 3, MENU, 0);
	TURN_ON(1, 1, MENU, 4);
	rested();
	press(0);
	TURN(INSIDE(CROWN_RELEASE_MS), 1, 0);
	TURN_ON(INSIDE(CROWN_RELEASE_MS), 1, MENU, 0);
	s_now += CROWN_RELEASE_MS - 2 * INSIDE(CROWN_RELEASE_MS);
	TURN_ON(0, 1, MENU, 0);
	DUE_ON(MENU, 1);
	rested();
}

/* A dark screen: nothing that waited is left, nor a turn; the finger that presses still is */
static void dark(void)
{
	TURN(0, 3, 0);
	crown_guard_dark(&s_guard);
	CHECK(crown_guard_wait(&s_guard, s_now) < 0);
	TURN(1, 1, 0);
	DUE(1);
	crown_guard_dark(&s_guard);
	TURN(1, 1, 0);
	DUE(1);
	rested();
	crown_guard_dark(&s_guard);
	TURN(1, 1, 0);
	DUE(1);
	rested();
	press(0);
	TURN(1, 3, 0);
	crown_guard_dark(&s_guard);
	TURN(1, 1, 0);
	CHECK(crown_guard_wait(&s_guard, s_now) < 0);
	rested();
	key(0, true);
	crown_guard_dark(&s_guard);
	TURN(1, 8, 0);
	key(1, false);
	after();
}

/* Made-up contacts of the shapes a finger and a turn have on the watch. Their times are not taken
 * from the guard's: they say whether those are right */
static void as_on_the_wrist(void)
{
	/* Three contacts close together, the last of them over a detent, then the finger is still
	 * and presses */
	TURN(0, 1, 0);
	TURN(25, 1, 0);
	TURN(15, 1, 0);
	key(240, true);
	press(0);
	/* While the key is down and as it comes up */
	TURN(60, 1, 0);
	TURN(100, 1, 0);
	key(5, false);
	TURN(5, -1, 0);
	TURN(115, 1, 0);
	/* The next press, with a contact after the one before and long before its own */
	TURN(190, 1, 0);
	key(220, true);
	press(0);
	key(130, false);
	TURN(700, -1, 0);
	key(320, true);
	press(0);
	key(130, false);
	rested();
	/* Two contacts that polls of the port find farther apart than they were */
	TURN(0, 1, 0);
	TURN(60, 1, 0);
	key(90, true);
	press(0);
	key(130, false);

	/* A turn that begins soon after a press, with nothing lost */
	TURN(40, -1, 0);
	TURN(200, 1, 0);
	TURN(20, 1, 0);
	TURN(20, 1, 0);
	TURN(25, 1, 4);
	TURN(190, 1, 1);
	rested();
	/* A slow one, whose contacts are a tenth of a second apart, begins with the second */
	TURN(0, 1, 0);
	TURN(100, 1, 2);
	TURN(130, 1, 1);
	TURN(160, 1, 1);
	TURN(190, 1, 1);
	rested();
}

void test_crown_guard(void)
{
	static void (*const cases[])(void) = {
		from_rest,  goes_on,	   reversed,	  turning, before_a_press,
		while_down, after_a_press, another_layer, dark,	   as_on_the_wrist,
	};

	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		/* Far from the wrap, then with the wrap at each of many places of the case */
		for (uint32_t before = 0; before < 12000; before = before ? before + 41 : 1) {
			for (s_dir = -1; s_dir <= 1; s_dir += 2) {
				int failures = test_failures;

				s_guard = (struct crown_guard){ 0 };
				s_now = before ? 0U - before : 100000;
				cases[i]();
				if (test_failures != failures) {
					printf("  in case %u, from %u ms before the wrap\n",
					       (unsigned int)i, (unsigned int)before);
					return;
				}
			}
		}
	}
}
