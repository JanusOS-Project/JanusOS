// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * wm tests: Breathe (wm/breathe/), the firmware's own surface, its controller called as the app
 * manager calls it and its page, tapped by a finger and turned by the crown. The test moves the
 * clock: the time that the system tells is ahead of the kernel's by as much as the test has let
 * pass, through the linker, so a session of minutes takes none. The one timer that runs on the
 * kernel's, which sends the pulse at the end, is caught as it is made, and the test lets it expire.
 * The test is the haptics service as well, and keeps the last score it was sent.
 */
#include "harness.h"
#include "settings_pages.h"

#include "breathe/breathe.h"
#include "datacenter/datacenter.h"
#include "datacenter/fields.h"
#include "datacenter/topics/haptics.h"
#include "datacenter/topics/system.h"
#include "gui/breath.h"
#include "gui/motion.h"
#include "wm/display.h"
#include "wm/input.h"
#include "wm/page_manager.h"

#include <string.h>

/* Of 60000 ms, 7 breaths */
#define BREATH_MS 8571
/* How long the haptics service has the motor run for the crown and for an alert, by default */
#define DETENT_MS 20
#define ALERT_MS  300
/* As the page counts them (wm/breathe/breathe.c) */
enum {
	READY,
	RUNNING,
	DONE,
};

/* How far the clock is ahead of the kernel's */
static uint32_t s_ahead;

uint32_t __real_osal_time_ms(void);
uint32_t __wrap_osal_time_ms(void);

uint32_t __wrap_osal_time_ms(void)
{
	return __real_osal_time_ms() + s_ahead;
}

/* The one timer there is at a time that waits for seconds and is no reply's */
static struct {
	osal_timer_t timer;
	void (*fn)(void *arg);
	void *arg;
	uint32_t ms;
} s_late;

osal_timer_t __real_osal_timer_create(void (*cb)(void *), void *arg, uint32_t period_ms,
				      bool periodic);
osal_timer_t __wrap_osal_timer_create(void (*cb)(void *), void *arg, uint32_t period_ms,
				      bool periodic);
void __real_osal_timer_delete(osal_timer_t t);
void __wrap_osal_timer_delete(osal_timer_t t);

osal_timer_t __wrap_osal_timer_create(void (*cb)(void *), void *arg, uint32_t period_ms,
				      bool periodic)
{
	osal_timer_t t = __real_osal_timer_create(cb, arg, period_ms, periodic);

	if (period_ms > 30000 && !periodic) {
		s_late.timer = t;
		s_late.fn = cb;
		s_late.arg = arg;
		s_late.ms = period_ms;
	}
	return t;
}

void __wrap_osal_timer_delete(osal_timer_t t)
{
	if (t && t == s_late.timer)
		s_late.timer = NULL;
	__real_osal_timer_delete(t);
}

static dc_exec_t s_ex;
static struct pm_page *s_page;
static lv_obj_t *s_root;
/* The scores so far, and the last one */
static unsigned int s_scores;
static struct dc_haptics_score s_score;

static void on_score(dc_call_t call, const void *args, void *user)
{
	(void)user;
	s_scores++;
	s_score = *(const struct dc_haptics_score *)args;
	dc_reply(call, DC_OK, NULL);
}

static void kick(void *user)
{
	(void)user;
}

/* How many scores came since the last time asked */
static unsigned int scores(void)
{
	unsigned int before = s_scores;

	dc_exec_run(s_ex);
	return s_scores - before;
}

static const struct dc_topic *topic(void)
{
	return breathe_desc.topics[0];
}

static uint32_t session(const char *name)
{
	const struct dc_field *f = dc_field_find(topic(), name);
	uint32_t data[16];
	int64_t v = -1;

	CHECK(topic()->size <= sizeof(data));
	CHECK(f && dc_read(topic(), data, topic()->size) == DC_OK &&
	      dc_field_get_int(f, data, &v) == DC_OK);
	return (uint32_t)v;
}

static void count_topic(const struct dc_topic_info *info, void *user)
{
	if (info->t == topic())
		((unsigned int *)user)[0] = info->count;
	if (info->t == breathe_desc.events || info->t == &dc_system_screen)
		((unsigned int *)user)[1] += info->subscribers;
}

/* How often the topic was published */
static unsigned int published(void)
{
	unsigned int n[2] = { 0 };

	dc_foreach(count_topic, n);
	return n[0];
}

/* Who listens to the page and to the screen */
static unsigned int listeners(void)
{
	unsigned int n[2] = { 0 };

	dc_foreach(count_topic, n);
	return n[1];
}

static bool seen(const char *name)
{
	lv_obj_t *obj = part(s_root, name);

	lv_obj_update_layout(s_root);
	return obj && lv_obj_is_visible(obj);
}

/* The part of the page that is there, alone, and the one of the two flowers that belongs to it */
static void page_is(int state, bool flower_done, unsigned int line)
{
	bool right = seen("before") == (state == READY) && seen("during") == (state == RUNNING) &&
		     seen("after") == (state == DONE) && seen("flower") == !flower_done &&
		     seen("flowerDone") == flower_done;

	if (session("state") != (uint32_t)state || !right) {
		printf("  FAIL %s:%u: state %u, parts %d %d %d, flowers %d %d\n", __FILE__, line,
		       (unsigned int)session("state"), seen("before"), seen("during"),
		       seen("after"), seen("flower"), seen("flowerDone"));
		test_failures++;
	}
}

static void says(const char *name, const char *text, unsigned int line)
{
	lv_obj_t *label = part(s_root, name);

	if (label && (strcmp(lv_label_get_text(label), text) || !seen(name))) {
		/* The console takes ASCII alone */
		printf("  FAIL %s:%u: %s does not say it\n", __FILE__, line, name);
		test_failures++;
	}
}

/* That many ms later, and the turns of the GUI that see it */
static void later(uint32_t ms)
{
	s_ahead += ms;
	run_for(50);
}

/* The session at so many ms after its start, which is ahead */
static void at(uint32_t ms)
{
	uint32_t gone = osal_time_ms() - session("start");

	CHECK(gone < ms);
	later(ms - gone);
}

static void screen(uint8_t state)
{
	const struct dc_system_screen s = { .state = state };

	CHECK_EQ(dc_publish(&dc_system_screen, &s, sizeof(s)), DC_OK);
	run_for(10);
}

/* A turn by so many options, which take six contacts of the crown each, its motion to the end */
static bool turn(int options)
{
	const struct wm_input ev = { .kind = WM_INPUT_CROWN_TURN,
				     .steps = options,
				     .phases = 6 * options };
	bool taken = pm_page_turn(s_page, &ev);

	run_for(1100);
	return taken;
}

static bool times_out(void)
{
	return wm_display_next(false, false, 60000, 10000) == DISPLAY_TIMEOUT;
}

static void touch(const char *name)
{
	tap(s_root, name);
	run_for(20);
}

/* Start, or Again, begins a session of so many minutes, and the rhythm is sent once and whole */
static void begin(const char *button, unsigned int minutes, unsigned int line)
{
	uint32_t before = osal_time_ms(), start;
	bool right;

	(void)scores();
	touch(button);
	start = session("start");
	right = scores() == 1 && start - before < 100 && session("length") == minutes &&
		s_score.start_ms == start + BREATH_LEAD_MS && s_score.round_ms == BREATH_MS &&
		s_score.rounds == minutes * BREATHS_A_MINUTE && s_score.count == 17;
	for (unsigned int i = 0; right && i < s_score.count; i++) {
		uint32_t next = i + 1 < s_score.count ? s_score.pulse[i + 1].at_ms : BREATH_IN_MS;

		right = s_score.pulse[i].on_ms > DETENT_MS &&
			s_score.pulse[i].at_ms + s_score.pulse[i].on_ms < next;
		/* Each gap is a tenth longer than the one before it */
		if (right && i > 0 && i + 1 < s_score.count) {
			uint32_t gap = s_score.pulse[i].at_ms - s_score.pulse[i - 1].at_ms;

			right = LV_ABS((int)(next - s_score.pulse[i].at_ms) * 10 - (int)gap * 11) <
				30;
		}
	}
	/* The pulse at the end is sent while the last breath goes out, after its last tap */
	right = right && s_late.timer &&
		s_late.ms == breath_begins(minutes * BREATHS_A_MINUTE - 1) + BREATH_IN_MS;
	if (!right) {
		printf("  FAIL %s:%u: the session does not begin as it should\n", __FILE__, line);
		test_failures++;
	}
	CHECK_EQ(s_score.pulse[0].at_ms, 0);
	CHECK(!times_out());
}

/* The time has come for the pulse at the end: one, long, as the last breath is over */
static void last_pulse(unsigned int line)
{
	uint32_t over = session("start") + breath_begins(session("length") * BREATHS_A_MINUTE);

	CHECK(s_late.timer != NULL);
	if (!s_late.timer)
		return;
	s_late.fn(s_late.arg);
	if (scores() != 1 || s_score.start_ms != over || s_score.rounds != 1 ||
	    s_score.count != 1 || s_score.pulse[0].at_ms != 0 ||
	    s_score.pulse[0].on_ms != ALERT_MS) {
		printf("  FAIL %s:%u: no pulse at the end\n", __FILE__, line);
		test_failures++;
	}
}

/* The minutes are chosen with the crown, from 1 to 5, and are kept */
static void minutes(void)
{
	page_is(READY, false, __LINE__);
	CHECK_EQ(session("minutes"), 1);
	CHECK_EQ(lv_roller_get_selected(part(s_root, "minutes")), 0);
	CHECK(turn(2));
	CHECK_EQ(session("minutes"), 3);
	CHECK(turn(9));
	CHECK_EQ(session("minutes"), 5);
	CHECK(turn(-3));
	CHECK_EQ(session("minutes"), 2);
	breathe_desc.system->leave();
	CHECK_EQ(breathe_desc.system->enter(), 0);
	run_for(20);
	CHECK_EQ(session("minutes"), 2);
	CHECK_EQ(lv_roller_get_selected(part(s_root, "minutes")), 1);
	CHECK(times_out());
}

/* A session of two minutes with the screen on: the words, the minutes left, the pulse at the end */
static void whole(void)
{
	begin("start", 2, __LINE__);
	page_is(RUNNING, false, __LINE__);
	at(1000);
	says("word", "Be still and breathe", __LINE__);
	says("left", "2 minutes left", __LINE__);
	CHECK(!seen("end"));
	at(BREATH_LEAD_MS + 1500);
	says("word", "Breathe in", __LINE__);
	CHECK(gui_motion_busy());
	at(BREATH_LEAD_MS + BREATH_IN_MS + 2000);
	says("word", "Breathe out", __LINE__);
	/* The crown moves nothing during a session, and says so */
	CHECK(!turn(2));
	CHECK_EQ(session("minutes"), 2);
	at(breath_begins(7) - 200);
	says("left", "2 minutes left", __LINE__);
	at(breath_begins(7) + 100);
	says("left", "1 minute left", __LINE__);
	CHECK_EQ(session("phase"), BREATH_IN);
	CHECK(!times_out());
	CHECK_EQ(scores(), 0);
	at(breath_begins(13) + BREATH_IN_MS + 100);
	last_pulse(__LINE__);
	page_is(RUNNING, false, __LINE__);
	at(breath_begins(14));
	page_is(DONE, true, __LINE__);
	says("done", "Done", __LINE__);
	says("wholeMinutes", "2 minutes, 14 breaths", __LINE__);
	CHECK(!seen("seconds") && !seen("both"));
	/* The last pulse is under way: nothing ends it */
	CHECK_EQ(scores(), 0);
	CHECK(s_late.timer == NULL);
	CHECK(times_out());
	run_for(50);
	CHECK(!gui_motion_busy());
	CHECK_EQ(session("length"), 0);
	/* Nor does leaving */
	breathe_desc.system->leave();
	CHECK_EQ(scores(), 0);
	CHECK_EQ(breathe_desc.system->enter(), 0);
	run_for(20);
	page_is(READY, false, __LINE__);
}

/* A touch offers the button that ends a session, for a while; what it says then of the session */
static void ended(void)
{
	begin("start", 2, __LINE__);
	at(BREATH_LEAD_MS + 1500);
	touch("during");
	CHECK(seen("end") && !seen("word"));
	later(2000);
	/* Again: from now on */
	touch("during");
	later(2000);
	CHECK(seen("end"));
	later(1200);
	CHECK(!seen("end") && seen("word"));
	page_is(RUNNING, false, __LINE__);

	/* Of less than nine tenths of a breath there is nothing to say */
	at(BREATH_LEAD_MS + 7500);
	touch("during");
	touch("end");
	page_is(READY, false, __LINE__);
	CHECK(scores() == 1 && s_score.count == 0);
	CHECK(s_late.timer == NULL && times_out());

	begin("start", 2, __LINE__);
	at(BREATH_LEAD_MS + 7700);
	touch("during");
	touch("end");
	page_is(DONE, true, __LINE__);
	says("seconds", "8 seconds, 1 breath", __LINE__);
	CHECK(scores() == 1 && s_score.count == 0);

	/* From there it goes on with the flower that is there, and OK is the way back */
	begin("again", 2, __LINE__);
	page_is(RUNNING, true, __LINE__);
	at(BREATH_LEAD_MS + 65000);
	says("wordAgain", "Breathe out", __LINE__);
	touch("during");
	CHECK(!seen("wordAgain"));
	touch("end");
	page_is(DONE, true, __LINE__);
	says("both", "1 min 5 s, 8 breaths", __LINE__);
	publish_language("zh");
	run_for(100);
	says("done", "完成", __LINE__);
	says("both", "1 分钟 5 秒，呼吸 8 次", __LINE__);
	touch("ok");
	page_is(READY, false, __LINE__);
	says("title", "呼吸", __LINE__);
	(void)scores();

	/* Not 60 seconds */
	begin("start", 2, __LINE__);
	at(1000);
	says("word", "停下来，好好呼吸", __LINE__);
	at(BREATH_LEAD_MS + 59600);
	says("left", "还有 2 分钟", __LINE__);
	touch("during");
	touch("end");
	says("wholeMinutes", "1 分钟，呼吸 7 次", __LINE__);
	publish_language("en");
	run_for(100);
	says("wholeMinutes", "1 minute, 7 breaths", __LINE__);
	touch("ok");
	(void)scores();
}

/* The arm goes down: the topic rests and the rhythm goes on, and the light shows what is felt */
static void dark(void)
{
	unsigned int before;

	begin("start", 2, __LINE__);
	at(BREATH_LEAD_MS + 1000);
	touch("during");
	screen(DC_SCREEN_OFF);
	before = published();
	at(breath_begins(3) + BREATH_IN_MS + 1000);
	at(breath_begins(8) + BREATH_IN_MS + 1000);
	CHECK_EQ(published(), before);
	CHECK_EQ(scores(), 0);
	screen(DC_SCREEN_ON);
	CHECK_EQ(session("phase"), BREATH_OUT);
	says("left", "1 minute left", __LINE__);
	CHECK(!seen("end"));
	/* And it goes on from there */
	at(breath_begins(9) + 100);
	CHECK_EQ(session("phase"), BREATH_IN);
	CHECK(!times_out());

	/* Over in the dark: felt, and seen as soon as there is light */
	screen(DC_SCREEN_OFF);
	last_pulse(__LINE__);
	at(breath_begins(14) + 90000);
	CHECK_EQ(session("state"), RUNNING);
	screen(DC_SCREEN_ON);
	run_for(20);
	page_is(DONE, true, __LINE__);
	says("wholeMinutes", "2 minutes, 14 breaths", __LINE__);
	CHECK_EQ(scores(), 0);
	touch("ok");
}

/* Leaving ends the session and the rhythm, and nothing listens or waits any more */
static void left(void)
{
	const unsigned int before = listeners();

	begin("start", 2, __LINE__);
	at(BREATH_LEAD_MS + 20000);
	breathe_desc.system->leave();
	CHECK(scores() == 1 && s_score.count == 0);
	CHECK(s_late.timer == NULL);
	CHECK(times_out());
	CHECK_EQ(listeners(), before - 2);
	run_for(50);
	page_is(READY, false, __LINE__);
	CHECK(!gui_motion_busy());
	/* A new visit begins at the beginning, with the minutes as they were */
	CHECK_EQ(breathe_desc.system->enter(), 0);
	run_for(20);
	page_is(READY, false, __LINE__);
	CHECK_EQ(session("minutes"), 2);
	CHECK_EQ(scores(), 0);
}

void test_breathe(void)
{
	lv_mem_monitor_t before = { 0 }, after = { 0 };

	publish_language("en");
	s_ex = dc_exec_create(kick, NULL);
	CHECK(s_ex != NULL);
	if (!s_ex)
		return;
	CHECK_EQ(dc_command_handle(&dc_haptics_score, s_ex, on_score, NULL), DC_OK);
	screen(DC_SCREEN_ON);
	s_page = pm_page_build(&breathe_desc, "root");
	CHECK(s_page != NULL);
	if (!s_page)
		return;
	pm_page_show(s_page);
	CHECK_EQ(breathe_desc.system->enter(), 0);
	run_for(50);
	s_root = pm_page_host(s_page);
	/* Whatever other tests have left moving, at its end */
	later(5000);
	wm_display_watch(false);

	minutes();
	whole();
	ended();
	dark();
	left();
	for (int round = 0; round < 2; round++) {
		lv_mem_monitor(&before);
		begin("start", 2, __LINE__);
		at(BREATH_LEAD_MS + 20000);
		breathe_desc.system->leave();
		CHECK_EQ(breathe_desc.system->enter(), 0);
		run_for(200);
		lv_mem_monitor(&after);
	}
	CHECK_EQ(after.used_cnt, before.used_cnt);

	breathe_desc.system->leave();
	pm_page_drop(s_page);
	run_for(50);
}
