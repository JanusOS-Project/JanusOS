// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * wm tests: the feedback of the launcher's crown turns, as docs/architecture/input.md has it,
 * taken by a spy in the haptics service's place. The root is the strip test_input_layers()
 * leaves: the system page in the middle, then hello0 to hello3, with the root layer on top.
 * Before the spy is registered, the asks of a turn are seen through the linker's wrap of
 * dc_call, which lets each one through to the data center unchanged.
 */

#include "harness.h"
#include "datacenter/datacenter.h"
#include "datacenter/topics/haptics.h"
#include "gui/gui.h"
#include "gui/honeycomb.h"
#include "gui/transition.h"
#include "layer/crown_guard.h"
#include "wm/app_manager.h"
#include "wm/input.h"
#include "wm/launcher.h"
#include "wm/layer.h"
#include <stdarg.h>
#include <string.h>

/* Those of the groups after this one too, as the spy stays for good */
#define PLAYS_MAX 192

/* A check of the test that failed, said at the test's line, as the checks of the harness say
 * theirs, with what was found */
static void fail_at(unsigned line, const char *fmt, ...) __attribute__((format(printf, 2, 3)));

static void fail_at(unsigned line, const char *fmt, ...)
{
	va_list ap;

	printf("  FAIL %u: ", line);
	va_start(ap, fmt);
	vprintf(fmt, ap);
	va_end(ap);
	printf("\n");
	test_failures++;
}

static const struct wm_input s_press = { .kind = WM_INPUT_CROWN_PRESS };

/* What the spy was asked to play, in order, with when */
static struct {
	char pattern[PLAYS_MAX][8];
	uint32_t at_ms[PLAYS_MAX];
	unsigned count;
} s_play;

/* The clock around the last crown event */
static uint32_t s_from, s_to;

/* The calls into the data center, through the linker (CMakeLists.txt wraps dc_call), each passed
 * on unchanged. While the test counts the asks of one crown event, a call to haptics/play is
 * counted with what its caller gave and what the data center answered. So the test sees what a
 * turn asks before any handler takes it, as on a system without the service: whether each ask
 * counted was the detent, as the launcher sends it, fire and forget */
static bool s_counting;
static unsigned s_asks;
static bool s_ask_expected = true;
static uint32_t s_ask_at;
static int s_ask_status;

int __real_dc_call(const struct dc_topic *c, const void *args, size_t size, dc_exec_t reply_ex,
		   dc_done_fn done, void *user, uint32_t timeout_ms, dc_call_t *out);
int __wrap_dc_call(const struct dc_topic *c, const void *args, size_t size, dc_exec_t reply_ex,
		   dc_done_fn done, void *user, uint32_t timeout_ms, dc_call_t *out);

int __wrap_dc_call(const struct dc_topic *c, const void *args, size_t size, dc_exec_t reply_ex,
		   dc_done_fn done, void *user, uint32_t timeout_ms, dc_call_t *out)
{
	int status = __real_dc_call(c, args, size, reply_ex, done, user, timeout_ms, out);

	/* The topic comes first: a call of any other, from any thread, never reads what belongs
	 * to the gui thread's count */
	if (c != &dc_haptics_play || !s_counting)
		return status;
	s_asks++;
	s_ask_status = status;
	/* Fire and forget, as the launcher sends a detent: its arguments present and whole,
	 * nothing to answer, no call kept, no time to wait */
	s_ask_expected = s_ask_expected && args != NULL && size == sizeof(struct dc_haptics_play) &&
			 reply_ex == NULL && done == NULL && user == NULL &&
			 timeout_ms == DC_NO_TIMEOUT && out == NULL;
	if (args && size == sizeof(struct dc_haptics_play)) {
		const struct dc_haptics_play *a = args;
		bool detent = !strncmp(a->pattern, "detent", sizeof a->pattern);

		/* The pattern whole, terminator included. When it was asked is kept for once the
		 * event that asked is over and its clock closed */
		s_ask_expected = s_ask_expected && detent;
		s_ask_at = a->at_ms;
	}
	return status;
}

unsigned int test_alerts;
unsigned int test_searches;
int test_alert_status = DC_OK;

void test_plays_forget(void)
{
	s_play.count = 0;
}

unsigned int test_plays(void)
{
	return s_play.count;
}

static void on_play(dc_call_t call, const void *args, void *user)
{
	const struct dc_haptics_play *a = args;
	unsigned i;

	(void)user;
	/* None of the crown's: those of test_phone.c and test_alert.c, which have no handler */
	if (!strncmp(a->pattern, "alert", sizeof(a->pattern))) {
		test_alerts++;
		dc_reply(call, test_alert_status, NULL);
		return;
	}
	if (!strncmp(a->pattern, "search", sizeof(a->pattern))) {
		test_searches++;
		dc_reply(call, DC_OK, NULL);
		return;
	}
	i = s_play.count++;
	if (i >= PLAYS_MAX) {
		printf("  FAIL: asked for a %uth play, the spy keeps %u\n", i + 1, PLAYS_MAX);
		test_failures++;
		dc_reply(call, DC_OK, NULL);
		return;
	}
	CHECK(memchr(a->pattern, 0, sizeof(a->pattern)) != NULL);
	if (memchr(a->pattern, 0, sizeof(a->pattern)))
		strcpy(s_play.pattern[i], a->pattern);
	s_play.at_ms[i] = a->at_ms;
	dc_reply(call, DC_OK, NULL);
}

static bool on_top(const char *name)
{
	const struct layer *top = layer_top();

	return top && !strcmp(top->name, name);
}

/* A crown turn as the port sends it, with what it asked the spy delivered before this returns:
 * whether the layer on top took it. Armed by the test, the count of the asks through the linker's
 * wrap covers this turn's input alone: it ends before the data center runs */
static bool turn(int steps, int phases)
{
	const struct wm_input ev = { .kind = WM_INPUT_CROWN_TURN,
				     .steps = steps,
				     .phases = phases };
	bool taken;

	s_from = osal_time_ms();
	taken = wm_input(&ev);
	s_counting = false;
	s_to = osal_time_ms();
	dc_exec_run(gui_dc_exec());
	return taken;
}

static void press(void)
{
	s_from = osal_time_ms();
	CHECK(wm_input(&s_press));
	s_to = osal_time_ms();
	dc_exec_run(gui_dc_exec());
}

static void forget_plays(void)
{
	s_play.count = 0;
}

/* The plays since the last forget: none, or one of this pattern, asked while the last crown
 * event was being handled */
static void played(const char *pattern, unsigned line)
{
	unsigned n = s_play.count;

	if (!*pattern) {
		if (n)
			fail_at(line, "%u plays asked for, none expected", n);
		return;
	}
	if (n != 1) {
		fail_at(line, "%u plays asked for, one expected", n);
		return;
	}
	if (strcmp(s_play.pattern[0], pattern))
		fail_at(line, "played \"%s\", \"%s\" expected", s_play.pattern[0], pattern);
	if (s_play.at_ms[0] < s_from || s_play.at_ms[0] > s_to || s_play.at_ms[0] > osal_time_ms())
		fail_at(line, "asked at %u, outside %u..%u", s_play.at_ms[0], s_from, s_to);
}

/* The one ask of the counted turn: a detent, as the launcher sends it, fire and forget and
 * asked within the turn, which the data center took and had no handler for */
static void asked_detent_unhandled(unsigned line)
{
	CHECK_EQ(s_asks, 1);
	CHECK_EQ(s_ask_status, DC_ENOENT);
	if (!s_ask_expected)
		fail_at(line, "the ask was not a fire-and-forget detent of the turn");
	if (s_asks == 1 && (s_ask_at < s_from || s_ask_at > s_to))
		fail_at(line, "asked at %u, outside %u..%u", s_ask_at, s_from, s_to);
}

#define ASKED_DETENT_UNHANDLED() asked_detent_unhandled(__LINE__)

/* All the launcher has asked for since the last play checked has come in to the spy, and there
 * is none: nothing asked earlier can stand in for the answer to the input that comes. The count
 * starts over only once that is found */
static void no_stray_plays(unsigned line)
{
	dc_exec_run(gui_dc_exec());
	if (s_play.count)
		fail_at(line, "%u plays asked for since the last one checked, none expected",
			s_play.count);
	forget_plays();
}

/* Turns of the gui until the launcher starts moving on its own: the launch the zoom's glide
 * begins at the open stop, or the return home it begins there */
static void until_animating(void)
{
	for (int i = 0; i < 200 && !launcher_animating(); i++) {
		osal_sleep_ms(5);
		gui_step();
	}
	CHECK(launcher_animating());
}

/* Turns of the gui until the launcher's reveal is under way and has got at least so far: the
 * menu opening or closing on its own, with nothing pending before it. How far it got */
static int reveal_under_way(int least)
{
	int reveal = launcher_viewport().reveal;

	for (int i = 0; i < 200 && reveal < least; i++) {
		osal_sleep_ms(5);
		gui_step();
		reveal = launcher_viewport().reveal;
	}
	return reveal;
}

/* Turns of the gui until the launcher's reveal has moved on from where it was, which shows it
 * in motion: it goes on with the display's frames, not with each turn. How far it got, negative
 * once it is over */
static int reveal_moved_from(int from)
{
	int reveal = launcher_viewport().reveal;

	for (int i = 0; i < 12 && reveal == from; i++) {
		osal_sleep_ms(5);
		gui_step();
		reveal = launcher_viewport().reveal;
	}
	return reveal;
}

/* Turns of the gui until the root is on top, or for 400 ms */
static void until_root(void)
{
	for (int i = 0; i < 80 && !on_top("root"); i++) {
		osal_sleep_ms(5);
		gui_step();
	}
}

/* The layer of this name on top */
static void expect_on_top(const char *name, unsigned line)
{
	if (!on_top(name))
		fail_at(line, "the %s layer is not on top", name);
}

/* The root alone on top: the menu closed, nothing launched */
static void at_root(unsigned line)
{
	expect_on_top("root", line);
	if (layer_count() != 1)
		fail_at(line, "%u layers, the root alone expected", (unsigned)layer_count());
}

/* The launcher on top and still: nothing of it moving */
static void launcher_still(unsigned line)
{
	expect_on_top("launcher", line);
	if (launcher_animating())
		fail_at(line, "the launcher is still moving");
}

/* The launcher on top, still, and its grid at rest */
static void launcher_at_rest(unsigned line)
{
	launcher_still(line);
	if (launcher_viewport().zoom != HONEY_NORMAL_ZOOM)
		fail_at(line, "the grid's zoom %d, its rest %d expected", launcher_viewport().zoom,
			HONEY_NORMAL_ZOOM);
}

/* A crown press, with nothing asked for it. Nothing asked since the last play checked may
 * stand in for its answer either */
static void press_quiet(unsigned line)
{
	no_stray_plays(line);
	press();
	played("", line);
	forget_plays();
}

/* A crown turn of so many steps and phases, with nothing but the play named to show for it:
 * none, or one of that pattern, asked while the turn was being handled. Nothing asked since the
 * last play checked may stand in for it. The play checked is dropped only once it has been */
static void turn_playing(int steps, int phases, const char *pattern, unsigned line)
{
	no_stray_plays(line);
	if (!turn(steps, phases))
		fail_at(line, "the turn of %d steps in %d phases was not taken", steps, phases);
	played(pattern, line);
	forget_plays();
}

/* A phase too few to be a turn yet, from rest: it waits, as it may be a finger's that is about to
 * press the crown (wm/layer/crown_guard.h), and the launcher hears nothing of it */
static void phase_waiting(int phase, unsigned line)
{
	no_stray_plays(line);
	if (turn(0, phase))
		fail_at(line, "a first phase was taken at once");
	no_stray_plays(line);
}

/* A turn already going on, whose phases reach the launcher one by one: a detent out and back, which
 * leaves the grid and the feedback's count as they were */
static void begin_turn(unsigned line)
{
	turn_playing(1, 4, "detent", line);
	turn_playing(-1, -4, "detent", line);
}

/* Three slow phases of a turn that goes on, each without a detent to show for it */
static void three_quiet_phases(unsigned line)
{
	for (int i = 0; i < 3; i++)
		turn_playing(0, 1, "", line);
}

/* A turn from rest, one phase at a time: the fourth brings the detent they are, whole */
static void slow_detent(unsigned line)
{
	for (int i = 0; i < 3; i++)
		phase_waiting(1, line);
	turn_playing(0, 1, "detent", line);
}

/* Three slow phases right after a press: they belong to it, as a finger turns the crown a little as
 * it presses, and go to no layer */
static void three_phases_of_a_press(unsigned line)
{
	no_stray_plays(line);
	for (int i = 0; i < 3; i++)
		if (turn(0, 1))
			fail_at(line, "a phase after a press was taken");
	no_stray_plays(line);
}

/* The menu opened by the crown from the root, and still: the press itself asks for nothing */
static void open_menu(unsigned line)
{
	at_root(line);
	press_quiet(line);
	expect_on_top("launcher", line);
	run_for(400);
	launcher_at_rest(line);
}

/* The finger across the grid by so much, from a point on no icon and held still until the
 * grid has no way left to coast: the grid ends exactly that much further, and the drag asked
 * for nothing */
static void drag(int dx, unsigned line)
{
	int x = launcher_viewport().x;

	finger(0, 146, 120, true);
	finger(20, 146 + dx, 120, true);
	finger(100, 146 + dx, 120, true);
	finger(20, 146 + dx, 120, false);
	run_for(300);
	if (launcher_viewport().x != x + dx)
		fail_at(line, "the grid at %d, %d expected", launcher_viewport().x, x + dx);
	no_stray_plays(line);
}

/* hello0, one pitch right of the face, at the center of the screen */
static void center_hello0(unsigned line)
{
	drag(-52 - launcher_viewport().x, line);
	CHECK_EQ(launcher_viewport().x, -52);
}

/* The grid still, its zoom back at rest, from an overview too */
static void settle(void)
{
	run_for(1800);
}

void test_launcher_haptics(void)
{
	const struct am_app *hello0 = am_find("hello0");

	/* The crown layer test leaves the root alone on top, with the menu's ops taken away */
	CHECK(hello0);
	at_root(__LINE__);
	launcher_prepare();

	/* Until a handler of haptics/play is registered, nothing takes the calls, as on a system
	 * without the service. The launcher's own turn asks all the same: seen through the linker's
	 * wrap of dc_call, one detent asked as fire and forget, which the data center answers with
	 * DC_ENOENT. The zoom follows the crown regardless */
	open_menu(__LINE__);
	s_counting = true;
	CHECK(turn(1, 4));
	ASKED_DETENT_UNHANDLED();
	run_for(100);
	CHECK(launcher_viewport().zoom > HONEY_NORMAL_ZOOM);
	CHECK(turn(-1, -4));
	settle();
	CHECK_EQ(launcher_viewport().zoom, HONEY_NORMAL_ZOOM);
	press();
	run_for(400);
	at_root(__LINE__);

	CHECK_EQ(dc_command_handle(&dc_haptics_play, gui_dc_exec(), on_play, NULL), DC_OK);

	/* From here on the spy takes every play, and each input's answer is checked on its own:
	 * nothing asked for between inputs is let go unnoticed. A turn while the menu opens is
	 * kept for the grid: a whole detent of phases, as less of it right after the press is the
	 * press's own. The press that opens the menu asks for nothing, and neither does the one
	 * that brings it back from a launched app */
	press_quiet(__LINE__);
	expect_on_top("launcher", __LINE__);
	three_phases_of_a_press(__LINE__);
	turn_playing(0, 1, "detent", __LINE__);
	run_for(400);
	launcher_still(__LINE__);
	CHECK(launcher_viewport().zoom > HONEY_NORMAL_ZOOM);
	/* The grid keeps the four phases the opening turns brought */
	turn_playing(0, -4, "detent", __LINE__);
	settle();
	CHECK_EQ(launcher_viewport().zoom, HONEY_NORMAL_ZOOM);

	/* Eight slow phases one way are a detent at the fourth and at the eighth: bounces in
	 * between add up to nothing until a whole detent has gone one way */
	slow_detent(__LINE__);
	no_stray_plays(__LINE__);
	CHECK(turn(0, -1));
	CHECK(turn(0, 1));
	CHECK(turn(0, -1));
	CHECK(turn(0, 1));
	no_stray_plays(__LINE__);
	three_quiet_phases(__LINE__);
	turn_playing(0, 1, "detent", __LINE__);
	settle();
	CHECK_EQ(launcher_viewport().zoom, HONEY_NORMAL_ZOOM);

	/* The lower stop: a whole turn to it is a detent. Then a turn into it is an edge, once;
	 * the turns into it after that say nothing until a turn moves the grid */
	turn_playing(-8, -32, "detent", __LINE__);
	turn_playing(0, -2, "", __LINE__);
	turn_playing(0, -2, "edge", __LINE__);
	turn_playing(-1, -4, "", __LINE__);
	turn_playing(1, 4, "detent", __LINE__);
	/* From short of the stop, a turn onto it is still a detent; a push into it an edge in
	 * two, and a turn back a detent at once, not the other half of that edge */
	turn_playing(-1, -4, "detent", __LINE__);
	turn_playing(0, -2, "", __LINE__);
	turn_playing(1, 4, "detent", __LINE__);
	/* The grid is where the crown has it, short of the overview by that detent, for as long as
	 * there is time to look, and goes back by itself */
	run_for(900);
	CHECK_EQ(launcher_viewport().zoom, 129);
	turn_playing(4, 16, "detent", __LINE__);
	settle();
	CHECK_EQ(launcher_viewport().zoom, HONEY_NORMAL_ZOOM);

	/* A touch starts the feedback over: phases counted before it are not the first part of
	 * the detent after it. The three before it say nothing, each on its own, and so does the
	 * touch, checked once its asks have had their turn to come in */
	begin_turn(__LINE__);
	three_quiet_phases(__LINE__);
	finger(0, 10, 10, true);
	finger(50, 10, 10, false);
	no_stray_plays(__LINE__);
	three_quiet_phases(__LINE__);
	turn_playing(0, 1, "detent", __LINE__);

	/* The grid dragged by half a pitch: the drag starts the feedback over too, and the
	 * crown says nothing while the finger is down */
	{
		int x = launcher_viewport().x;

		finger(0, 146, 120, true);
		finger(20, 94, 120, true);
		for (int i = 0; i < 6; i++) {
			turn_playing(1, 4, "", __LINE__);
			finger(20, 94, 120, true);
		}
		finger(20, 94, 120, false);
		run_for(300);
		CHECK_EQ(launcher_viewport().x, x - 52);
		no_stray_plays(__LINE__);
	}
	center_hello0(__LINE__);
	slow_detent(__LINE__);
	settle();
	turn_playing(0, -4, "detent", __LINE__);
	settle();
	CHECK_EQ(launcher_viewport().zoom, HONEY_NORMAL_ZOOM);

	/* A tap on hello0 at the center launches without the dial, and the turns that follow it
	 * say nothing: a trailing detent must not undo it. The two phases before it say nothing
	 * too, each on its own, and so does the tap, checked once its asks have had their turn to
	 * come in. The crown press that comes back starts the feedback over: the second detent
	 * after it takes four phases too */
	begin_turn(__LINE__);
	turn_playing(0, 1, "", __LINE__);
	turn_playing(0, 1, "", __LINE__);
	finger(0, 120, 120, true);
	finger(50, 120, 120, false);
	no_stray_plays(__LINE__);
	turn_playing(1, 4, "", __LINE__);
	run_for(900);
	CHECK_EQ(am_state(hello0), AM_FOREGROUND);
	expect_on_top("launched", __LINE__);
	press_quiet(__LINE__);
	run_for(900);
	launcher_at_rest(__LINE__);
	slow_detent(__LINE__);
	three_quiet_phases(__LINE__);
	turn_playing(0, 1, "detent", __LINE__);
	turn_playing(-1, -4, "detent", __LINE__);

	/* The open stop, as the dial reaches it: three detents of turn, then the fourth. A turn
	 * on into the stop is an edge, and latches it for the launch that follows */
	for (int i = 0; i < 3; i++) {
		turn_playing(1, 4, "detent", __LINE__);
		run_for(50);
	}
	turn_playing(4, 16, "detent", __LINE__);
	turn_playing(1, 4, "edge", __LINE__);
	/* The launch the glide begins does not announce the stop again. A turn back scrubs it
	 * with a detent, and a turn on into it opens it again, with a detent */
	until_animating();
	run_for(40);
	turn_playing(1, 4, "", __LINE__);
	turn_playing(-1, -4, "detent", __LINE__);
	turn_playing(1, 4, "detent", __LINE__);
	run_for(700);
	CHECK_EQ(am_state(hello0), AM_FOREGROUND);
	expect_on_top("launched", __LINE__);
	press_quiet(__LINE__);
	run_for(900);
	launcher_at_rest(__LINE__);

	/* Coming to the stop in one turn, nothing is announced there; the launch that follows is
	 * the stop itself. Two phases into it, then two more, are one edge; a detent after that
	 * says nothing more, and a turn back is a detent */
	turn_playing(7, 28, "detent", __LINE__);
	until_animating();
	run_for(40);
	turn_playing(0, 2, "", __LINE__);
	turn_playing(0, 2, "edge", __LINE__);
	turn_playing(1, 4, "", __LINE__);
	turn_playing(-1, -4, "detent", __LINE__);
	run_for(700);
	launcher_at_rest(__LINE__);
	if (am_state(hello0) == AM_FOREGROUND)
		fail_at(__LINE__, "hello0 is in the foreground");

	/* The grid back on its center, where a dial turn to the stop launches the home page,
	 * and the menu closes behind it. A turn on into that launch announces the stop, once;
	 * a turn back keeps the menu, with a detent */
	drag(-launcher_viewport().x, __LINE__);
	CHECK_EQ(launcher_viewport().x, 0);
	turn_playing(7, 28, "detent", __LINE__);
	until_animating();
	run_for(40);
	turn_playing(1, 4, "edge", __LINE__);
	turn_playing(1, 4, "", __LINE__);
	turn_playing(-1, -4, "detent", __LINE__);
	run_for(400);
	launcher_at_rest(__LINE__);

	/* The stop announced before the launch is not announced again after the handoff into
	 * it: the launch keeps what the turns before it counted */
	turn_playing(7, 28, "detent", __LINE__);
	turn_playing(1, 4, "edge", __LINE__);
	until_animating();
	run_for(40);
	turn_playing(1, 4, "", __LINE__);
	turn_playing(-1, -4, "detent", __LINE__);
	run_for(400);
	launcher_still(__LINE__);

	/* The crown press that closes the menu starts the feedback over, and so does the one
	 * that opens it: the two phases before the close are not the first half of a detent
	 * after the reopen, the first of which is whole as it comes. The press closes the menu
	 * though the grid still zooms after them. Neither press asks for anything */
	settle();
	begin_turn(__LINE__);
	turn_playing(0, 2, "", __LINE__);
	run_for(80);
	CHECK(launcher_viewport().zoom > HONEY_NORMAL_ZOOM);
	press_quiet(__LINE__);
	run_for(400);
	at_root(__LINE__);
	press_quiet(__LINE__);
	three_phases_of_a_press(__LINE__);
	turn_playing(0, 1, "detent", __LINE__);
	turn_playing(0, 2, "", __LINE__);
	turn_playing(0, 2, "detent", __LINE__);
	run_for(400);
	launcher_still(__LINE__);
	settle();
	press_quiet(__LINE__);
	run_for(400);
	at_root(__LINE__);

	/* A whole detent one way while the menu closes on its own press says nothing: the launcher
	 * is still on top, its reveal under way, and the menu closes to the root all the same */
	press_quiet(__LINE__);
	run_for(400);
	launcher_at_rest(__LINE__);
	press_quiet(__LINE__);
	expect_on_top("launcher", __LINE__);
	{
		int reveal = reveal_under_way(TR_ONE / 4);
		int after;

		CHECK(reveal >= TR_ONE / 4);
		after = reveal_moved_from(reveal);
		CHECK(after >= 0);
		CHECK(after < reveal);
	}
	turn_playing(1, 4, "", __LINE__);
	until_root();
	at_root(__LINE__);

	/* Opened again and pressed while its reveal is part way: the press turns the reveal back,
	 * with the launcher on top until the root is. Then the menu is opened cleanly, at rest */
	press_quiet(__LINE__);
	expect_on_top("launcher", __LINE__);
	{
		int reveal = reveal_under_way(TR_ONE / 4);
		int after;

		CHECK(reveal >= TR_ONE / 4);
		after = reveal_moved_from(reveal);
		CHECK(after > reveal);
	}
	press_quiet(__LINE__);
	expect_on_top("launcher", __LINE__);
	CHECK(launcher_viewport().reveal >= 0);
	until_root();
	at_root(__LINE__);
	press_quiet(__LINE__);
	run_for(450);
	launcher_at_rest(__LINE__);

	/* Phases one at a time: two one way, one back and three on. The first five say nothing,
	 * each on its own; the sixth is the detent four of them make. So from rest, where the five
	 * wait, and in a turn that goes on, where each reaches the grid */
	{
		const int phases[] = { 1, 1, -1, 1, 1, 1 };

		for (unsigned i = 0; i < 5; i++)
			phase_waiting(phases[i], __LINE__);
		turn_playing(0, phases[5], "detent", __LINE__);
		turn_playing(0, -4, "detent", __LINE__);
		for (unsigned i = 0; i < 6; i++)
			turn_playing(0, phases[i], i < 5 ? "" : "detent", __LINE__);
	}
	turn_playing(0, -4, "detent", __LINE__);
	settle();
	CHECK_EQ(launcher_viewport().zoom, HONEY_NORMAL_ZOOM);

	/* A lone phase from rest zooms the grid all the same once no press has come, and is the
	 * first of a detent's four */
	phase_waiting(1, __LINE__);
	run_for(CROWN_HOLD_MS + 100);
	CHECK(launcher_viewport().zoom > HONEY_NORMAL_ZOOM);
	turn_playing(0, 2, "", __LINE__);
	turn_playing(0, 1, "detent", __LINE__);
	settle();
	CHECK_EQ(launcher_viewport().zoom, HONEY_NORMAL_ZOOM);
	press_quiet(__LINE__);
	until_root();
	at_root(__LINE__);
	/* A last turn of the gui, and all the launcher had on its way to the spy has come in:
	 * nothing is asked for once the menu is closed */
	gui_step();
	no_stray_plays(__LINE__);
}

/* ms in which the grid keeps its size, which a turn of the crown would change at once */
static void unzoomed_for(uint32_t ms, unsigned line)
{
	unsigned zoomed = 0;

	for (uint32_t t = 0; t < ms; t += 5) {
		run_for(5);
		zoomed += launcher_viewport().zoom != HONEY_NORMAL_ZOOM;
	}
	if (zoomed)
		fail_at(line, "the grid zoomed in %u turns of the gui", zoomed);
}

/* What a finger turns the crown by as it presses it, in phases: before the press is seen, while the
 * key is down, as it lets go, and a little later */
struct jitter {
	int before, during, after, late;
};

/* A press by such a finger, for ms from the press on: the press is taken, once and at once, and no
 * layer hears of a turn, nor does the grid show one or ask for a pulse */
static void finger_press(const struct jitter *j, uint32_t ms, unsigned line)
{
	no_stray_plays(line);
	if (j->before && turn(0, j->before))
		fail_at(line, "a phase before the press was taken");
	unzoomed_for(25, line);
	wm_crown_key(true);
	press();
	unzoomed_for(30, line);
	if (j->during && turn(0, j->during))
		fail_at(line, "a phase with the key down was taken");
	unzoomed_for(20, line);
	wm_crown_key(false);
	if (j->after && turn(0, j->after))
		fail_at(line, "a phase as the key came up was taken");
	unzoomed_for(20, line);
	if (j->late && turn(0, j->late))
		fail_at(line, "a phase after the press was taken");
	unzoomed_for(ms, line);
	no_stray_plays(line);
}

/* A crown press does the menu's press whatever the grid is doing, and the little a finger turns the
 * crown as it presses does nothing: as the press opens the menu, closes it, and turns either back.
 * Without a watch face, as here, a press closes the menu wherever the grid is;
 * tests/scripts/launcher_press.bridge has one, and the slide to the clock */
void test_launcher_press(void)
{
	static const struct jitter jitters[] = {
		{ 0, 0, 0, 0 },	 { 1, 0, 0, 0 },   { 0, 1, 0, 0 },
		{ 0, 0, 1, 0 },	 { 0, 0, 0, -1 },  { 1, 1, -1, -1 },
		{ -2, 5, 1, 1 }, { 3, -9, 2, -3 }, { -3, 28, -3, 1 },
	};
	int x = launcher_viewport().x;

	settle();
	for (unsigned i = 0; i < sizeof(jitters) / sizeof(jitters[0]); i++) {
		const struct jitter *j = &jitters[i];

		/* From the root, which leaves a turn, and back to it */
		finger_press(j, 500, __LINE__);
		launcher_at_rest(__LINE__);
		finger_press(j, 500, __LINE__);
		at_root(__LINE__);
		/* The opening turned back, then the closing */
		press();
		finger_press(j, 500, __LINE__);
		at_root(__LINE__);
		press();
		run_for(500);
		launcher_at_rest(__LINE__);
		press();
		CHECK(reveal_under_way(TR_ONE / 4) >= 0);
		finger_press(j, 500, __LINE__);
		launcher_at_rest(__LINE__);
		press();
		run_for(500);
		at_root(__LINE__);
	}
	/* While the crown still turns, in the middle of a zoom */
	press();
	run_for(450);
	turn(-3, -12);
	run_for(100);
	CHECK(launcher_viewport().zoom < HONEY_NORMAL_ZOOM);
	press();
	run_for(500);
	at_root(__LINE__);
	/* And with a finger on the grid, which is at its size again */
	press();
	run_for(450);
	launcher_at_rest(__LINE__);
	finger(0, 146, 120, true);
	finger(20, 110, 120, true);
	press();
	run_for(500);
	finger(0, 110, 120, false);
	run_for(100);
	at_root(__LINE__);
	/* The grid where the tests after this one know it */
	press();
	run_for(450);
	launcher_at_rest(__LINE__);
	forget_plays();
	drag(x - launcher_viewport().x, __LINE__);
	press();
	run_for(500);
	at_root(__LINE__);
	forget_plays();
}
