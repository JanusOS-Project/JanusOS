// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The watch test of what a day with the watch opens, for the development RAM image of the HK10 Pro
 * Max+ only (-DJANUS_TEST_RAM_STEPS=daily_pages), as steps of the watch step runner
 * (watch_steps.h): the control center (docs/architecture/control-center.md) over the face, a page
 * of Settings, the launcher, Steps and a session of Breathe, with each way out of it and what its
 * buttons do; the parts of Steps (docs/architecture/steps.md); a session of Breathe with its pulses
 * (docs/architecture/breathing.md); the reminder to get up and the step goal in the dark
 * (docs/architecture/alerts.md); and the pages of Settings for the display, vibration, Do Not
 * Disturb and the reminder (docs/architecture/system-surfaces.md), which are opened and left: what
 * they do is settings_quiet's. All of it in English and then in Chinese, by the rows of DAY() and
 * PAGES_OF_SETTINGS().
 *
 * Each window must show the layer on top, the page's title and text in the language, no code point
 * that no font had, and what was under the center where it was. Neither a panel nor a phone nor a
 * sensor has to be there: what a page shows without is judged by what its topics say. The last
 * window of a language notes what staging has held at most. The language, the brightness, the
 * screen timeout, vibration and Do Not Disturb are put back however the run ends.
 *
 * A new page is a few rows in a part of DAY() or in one of its own: OPEN_APP() and TO_LAUNCHER()
 * for one of the launcher's, SETTING() for one of Settings', IN_CENTER() for one of the center's
 * own, and CENTER() and UNDER() for the center over it.
 */
#include "../watch_steps.h"

#include "apps/apps.h"
#include "datacenter/datacenter.h"
#include "datacenter/fields.h"
#include "datacenter/topics/health.h"
#include "datacenter/topics/quiet.h"
#include "datacenter/topics/settings.h"
#include "gui/breath.h"
#include "gui/gui.h"
#include "gui/preload.h"
#include "lvgl.h"
#include "osal/time.h"
#include "wm/display.h"
#include "wm/layer.h"

#include <errno.h>
#include <string.h>
#include <zephyr/sys/printk.h>
#include <zephyr/sys/util.h>

/* The screen timeout with which a step waits for the dark, and one longer than an alert stays, so
 * that it goes by itself and not with the light, in s */
#define SOON_S	2
#define LATER_S 30
/* How long an alert stays (wm/overlay/alert.c, SHOW_MS), and how far from that it may go */
#define ALERT_SHOWN_MS 10000
#define ALERT_SLACK_MS 500
/* How long the settings service may take to answer */
#define REPLY_MS 2000
/* A detent of the bar of the brightness, in percent (assets/system/control/brightness.xml), and how
 * many the test turns it by */
#define BAR_STEP  5
#define BAR_TURNS 2
/* What a detent moves the list of About and the content of Steps by, in px, and how many detents a
 * part of Steps is high (assets/system/steps/root.xml) */
#define LIST_STEP  56
#define STEPS_PART 7
/* A tap of Breathe's rhythm in ms, and how many a breath has (wm/breathe/breathe.c) */
#define TAP_MS	    30
#define BREATH_TAPS 17
/* The breaths after which the session is ended, once the next one has been breathed in: 23.7 s from
 * its start */
#define BREATHS 2

/* What the run changes and puts back, as its first step in a language found it */
static struct {
	bool noted;
	struct dc_settings_locale locale;
	struct dc_settings_display display;
	bool vibration;
} s_found;

/* The language asked for last */
static const char *s_language;

/* The one of two texts that is in it */
static const char *in_language(const char *en, const char *zh)
{
	return !strcmp(s_language, "zh") ? zh : en;
}

/* ---------------------------------------------------------------- settings */

static bool read_display(struct dc_settings_display *display)
{
	return dc_read(&dc_settings_display, display, sizeof(*display)) == DC_OK;
}

/* The change of the display's settings on its way: its status is 1 until the reply has come */
static struct {
	bool asked;
	int status;
} s_display;

static void display_set(int status, const void *result, void *user)
{
	ARG_UNUSED(result);
	ARG_UNUSED(user);
	s_display.status = status;
}

/* Set the fields of mask, as ws_step::action: 0 once the settings service has */
static int set_display(uint32_t mask, const struct dc_settings_display *value)
{
	const struct dc_settings_display_set change = { .mask = mask, .v = *value };

	if (!s_display.asked) {
		s_display.asked = true;
		s_display.status = 1;
		if (dc_call(&dc_settings_display_set, &change, sizeof(change), gui_dc_exec(),
			    display_set, NULL, REPLY_MS, NULL) != DC_OK) {
			s_display.status = -EIO;
		}
	}
	if (s_display.status == 1) {
		return 1;
	}
	s_display.asked = false;
	return s_display.status == DC_OK ? 0 : -EIO;
}

/* Whether the motor may move, and whether Do Not Disturb is on */
static bool vibrates(void)
{
	struct dc_settings_haptics haptics;

	return dc_read(&dc_settings_haptics, &haptics, sizeof(haptics)) == DC_OK && haptics.on;
}

static bool is_quiet(void)
{
	struct dc_quiet_now now;

	return dc_read(&dc_quiet_now, &now, sizeof(now)) == DC_OK && now.on;
}

static int set_timeout(uint16_t seconds)
{
	const struct dc_settings_display value = { .timeout_s = seconds };

	return set_display(BIT(DC_DISPLAY_TIMEOUT_S), &value);
}

static int set_language(const char *language)
{
	if (!s_found.noted) {
		if (dc_read(&dc_settings_locale, &s_found.locale, sizeof(s_found.locale)) !=
			    DC_OK ||
		    !read_display(&s_found.display)) {
			return -EIO;
		}
		s_found.vibration = vibrates();
		s_found.noted = true;
	}
	s_language = language;
	return ws_set_language(language);
}

static int english(void)
{
	return set_language("en");
}

static int chinese(void)
{
	return set_language("zh");
}

/* What the center's buttons have changed: asked for once, and not waited for */
static int put_back_buttons(void)
{
	const struct dc_settings_haptics_set felt = { .mask = BIT(DC_HAPTICS_ON),
						      .v.on = s_found.vibration };
	const struct dc_quiet_set off = { .choice = DC_QUIET_SET_OFF };
	static bool asked;
	int rc = DC_OK;

	if (asked || (vibrates() == s_found.vibration && !is_quiet())) {
		return DC_OK;
	}
	asked = true;
	if (vibrates() != s_found.vibration) {
		rc = dc_call(&dc_settings_haptics_set, &felt, sizeof(felt), NULL, NULL, NULL,
			     DC_NO_TIMEOUT, NULL);
	}
	if (rc == DC_OK && is_quiet()) {
		rc = dc_call(&dc_quiet_set, &off, sizeof(off), NULL, NULL, NULL, DC_NO_TIMEOUT,
			     NULL);
	}
	return rc;
}

/* The settings as they were found, and Do Not Disturb off, as it is at the start of an image from
 * RAM. A reply may still be the one to what the last step asked for, so what the settings say
 * decides, and not the reply */
static int put_back(void)
{
	struct dc_settings_display display;
	struct dc_settings_locale locale;
	int rc = 0;

	if (!s_found.noted) {
		return 0;
	}
	if (dc_read(&dc_settings_locale, &locale, sizeof(locale)) != DC_OK ||
	    !read_display(&display) || put_back_buttons() != DC_OK) {
		return -EIO;
	}
	if (strcmp(locale.language, s_found.locale.language)) {
		rc = ws_set_language(s_found.locale.language);
	} else if (display.brightness != s_found.display.brightness ||
		   display.timeout_s != s_found.display.timeout_s) {
		rc = set_display(BIT(DC_DISPLAY_BRIGHTNESS) | BIT(DC_DISPLAY_TIMEOUT_S),
				 &s_found.display);
	} else {
		return 0;
	}
	return rc < 0 ? rc : 1;
}

/* ---------------------------------------------------------------- what is on the screen */

/* The labels on the screen are in the language last asked for */
static bool translated(void)
{
	struct ws_labels labels = ws_labels();

	return !strcmp(s_language, "zh") ? labels.han > 0 : labels.all > 0 && !labels.han;
}

/* No code point has been missing since the last window that asked: a page fails for its own ones,
 * and the lines have how many there were in the run */
static bool all_drawn(void)
{
	static unsigned before;
	unsigned now = ws_missing();
	bool all = now == before;

	before = now;
	return all;
}

/* A screen of icons and numbers alone: only that nothing is missing */
static bool none_missing(char *note, size_t size)
{
	snprintk(note, size, "%u missing", ws_missing());
	return all_drawn();
}

/* The page's texts are in the language, and nothing is missing */
static bool text_drawn(char *note, size_t size)
{
	struct ws_labels labels = ws_labels();

	snprintk(note, size, "%u labels, %u Chinese, %u missing", labels.all, labels.han,
		 ws_missing());
	return all_drawn() && translated();
}

/* An object looked for by its XML id among those that can be seen: pages that are not shown stay on
 * the screen, hidden, and may have one of the same id */
struct search {
	const char *id;
	lv_obj_t *found;
};

static lv_obj_tree_walk_res_t find_seen(lv_obj_t *obj, void *user)
{
	struct search *s = user;
	const char *name = lv_obj_get_name(obj);

	if (lv_obj_is_hidden(obj)) {
		return LV_OBJ_TREE_WALK_SKIP_CHILDREN;
	}
	if (!name || strcmp(name, s->id) || !lv_obj_is_visible(obj)) {
		return LV_OBJ_TREE_WALK_NEXT;
	}
	s->found = obj;
	return LV_OBJ_TREE_WALK_END;
}

/* The one on the screen; NULL without */
static lv_obj_t *on_screen(const char *id)
{
	struct search s = { .id = id };

	lv_obj_tree_walk(lv_screen_active(), find_seen, &s);
	return s.found;
}

static bool seen(const char *id)
{
	return on_screen(id) != NULL;
}

/* The text of a label over all pages, a notice's or an alert's; NULL without one */
static const char *text_over(const char *id)
{
	lv_obj_t *label = lv_obj_find_by_name(lv_layer_top(), id);

	return label && lv_obj_check_type(label, &lv_label_class) && lv_obj_is_visible(label) ?
		       lv_label_get_text(label) :
		       NULL;
}

/* That one is the one of two texts that is in the language */
static bool says(const char *id, const char *en, const char *zh, char *note, size_t size)
{
	const char *text = text_over(id);

	snprintk(note, size, "\"%s\", %u missing", text ? text : "-", ws_missing());
	return all_drawn() && text && !strcmp(text, in_language(en, zh));
}

/* A field of one of a system surface's own topics, by its place among them; -1 without */
static int field_of(const char *app, unsigned place, const char *name)
{
	const struct apps_desc *desc = apps_lookup(app);
	const struct dc_topic *t = desc && place < desc->ntopics ? desc->topics[place] : NULL;
	const struct dc_field *f = t ? dc_field_find(t, name) : NULL;
	uint32_t data[32];
	int64_t value;

	if (!f || t->size > sizeof(data) || dc_read(t, data, t->size) != DC_OK ||
	    dc_field_get_int(f, data, &value) != DC_OK) {
		return -1;
	}
	return (int)value;
}

/* ---------------------------------------------------------------- touches */

/* A finger's contact, or its lift, so many ms after its first one */
struct contact {
	uint16_t at;
	int16_t x, y;
	bool down;
};

/* Report them as they are due, one a turn of the gui thread, as ws_step::action */
static int touch(const struct contact *c, unsigned count)
{
	static uint32_t began;
	static unsigned sent;
	int rc;

	if (!sent) {
		began = osal_time_ms();
	}
	if (osal_time_ms() - began < c[sent].at) {
		return 1;
	}
	rc = ws_touch(c[sent].x, c[sent].y, c[sent].down);
	if (!rc && ++sent < count) {
		return 1;
	}
	sent = 0;
	return rc;
}

/* A finger that pulls the center down, and lets go of it on the way */
static int pull(void)
{
	static const struct contact path[] = {
		{ 0, 205, 60, true },	 { 16, 205, 80, true },	   { 32, 205, 110, true },
		{ 48, 205, 140, true },	 { 64, 205, 170, true },   { 80, 205, 200, true },
		{ 96, 205, 230, true },	 { 112, 205, 260, true },  { 128, 205, 290, true },
		{ 144, 205, 320, true }, { 160, 205, 320, false },
	};

	return touch(path, ARRAY_SIZE(path));
}

/* ---------------------------------------------------------------- the control center */

/* The layer on top is the center's or that of one of its pages, which begins as its name does */
static bool center_on_top(void)
{
	const struct layer *top = layer_top();

	return top && !strncmp(top->name, "control", strlen("control"));
}

/* The center has come up. Its layer is there before that, while what the sheet is drawn of is made
 * ready and nothing moves */
static bool center_up(void)
{
	return center_on_top() && lv_screen_active() != layer_screen();
}

/* It has gone down, and its layer with it */
static bool center_gone(void)
{
	return !center_on_top() && lv_screen_active() == layer_screen();
}

static bool notice_up(void)
{
	return text_over("text") != NULL;
}

static bool no_phone(char *note, size_t size)
{
	return says("text", "Phone not connected", "手机没有连接", note, size);
}

/* The bar, the number over it and the setting are so many detents over the brightness found, or at
 * the end of the bar */
static bool bar_at(int detents, char *note, size_t size)
{
	lv_obj_t *bar = on_screen("level"), *percent = on_screen("percent");
	int want = MIN(s_found.display.brightness + detents * BAR_STEP, 100);
	struct dc_settings_display display;
	char text[8];
	int32_t value;

	if (!bar || !gui_component_value(bar, &value) || !percent || !read_display(&display)) {
		return false;
	}
	snprintk(text, sizeof(text), "%d%%", want);
	snprintk(note, size, "bar %d, \"%s\", setting %u", (int)value, lv_label_get_text(percent),
		 display.brightness);
	return value == want && display.brightness == want &&
	       !strcmp(lv_label_get_text(percent), text);
}

/* The setting has followed the bar: one value of it is on its way at a time */
static bool is_as_found(void)
{
	char unused[1];

	return bar_at(0, unused, sizeof(unused));
}

static bool is_brighter(void)
{
	char unused[1];

	return bar_at(BAR_TURNS, unused, sizeof(unused));
}

static bool bar_as_found(char *note, size_t size)
{
	return all_drawn() && bar_at(0, note, size) && translated();
}

static bool bar_brighter(char *note, size_t size)
{
	return all_drawn() && bar_at(BAR_TURNS, note, size) && translated();
}

static bool quiet_off(void)
{
	return !is_quiet();
}

static bool still_motor(void)
{
	return !vibrates();
}

/* A button that turns something on or off says so once its service has: the one of Do Not Disturb
 * until when it is on */
static bool quiet_until(char *note, size_t size)
{
	return is_quiet() && seen("quiet_when") && text_drawn(note, size);
}

static bool quiet_no_more(char *note, size_t size)
{
	return !is_quiet() && !seen("quiet_when") && none_missing(note, size);
}

/* The flashlight has the screen as bright as it can be, whatever is set, and gives that back */
static bool light_on(char *note, size_t size)
{
	unsigned percent = wm_display_brightness(0);

	snprintk(note, size, "light %u%%, %u missing", percent, ws_missing());
	return all_drawn() && percent == 100 && translated();
}

static bool light_off(char *note, size_t size)
{
	unsigned percent = wm_display_brightness(0);

	snprintk(note, size, "light %u%%", percent);
	return !percent;
}

/* ---------------------------------------------------------------- Steps */

/* Its topics, and what there is to show of the history (wm/steps/steps.c) */
enum {
	TODAY,
	HOURS,
	DAYS
};
enum {
	UNSET,
	NONE,
	WALKED,
	STATES
};

/* The day's count is there, or that nothing counts */
static bool today_is(bool counted)
{
	return seen("ring") && seen("count") == counted && seen("nothing") == !counted;
}

/* The page follows its topics a turn after the launch has ended: until then it shows what they were
 * the last time, or that nothing counts */
static bool today_shown(void)
{
	return today_is(field_of("steps", TODAY, "counted") == 1);
}

static bool today(char *note, size_t size)
{
	bool counted = field_of("steps", TODAY, "counted") == 1;

	snprintk(note, size, "%s, %u missing", counted ? "counted" : "not counted", ws_missing());
	return all_drawn() && today_is(counted) && translated();
}

/* Of the texts a page of the history has, the one for its state, and its chart unless nobody has
 * set the clock */
static bool history(unsigned place, const char *const texts[STATES], const char *chart, char *note,
		    size_t size)
{
	int state = field_of("steps", place, "state");
	bool ok = state >= 0 && state < STATES;

	for (int i = 0; i < STATES; i++) {
		ok &= seen(texts[i]) == (i == state);
	}
	snprintk(note, size, "state %d, %u missing", state, ws_missing());
	return all_drawn() && ok && seen(chart) == (state != UNSET) && translated();
}

static bool hours(char *note, size_t size)
{
	static const char *const texts[STATES] = { "hours_unset", "none", "most" };

	return history(HOURS, texts, "hours_chart", note, size);
}

static bool days(char *note, size_t size)
{
	static const char *const texts[STATES] = { "days_unset", "days_none", "mean" };

	return history(DAYS, texts, "days_chart", note, size);
}

/* A payload of one of its topics to fill, field by field */
struct payload {
	const struct dc_topic *topic;
	uint32_t data[32];
};

static bool blank(struct payload *p, unsigned place)
{
	const struct apps_desc *steps = apps_lookup("steps");

	memset(p, 0, sizeof(*p));
	p->topic = steps && place < steps->ntopics ? steps->topics[place] : NULL;
	return p->topic && p->topic->size <= sizeof(p->data);
}

static bool put(struct payload *p, const char *name, int value)
{
	const struct dc_field *f = dc_field_find(p->topic, name);

	return f && dc_field_set_int(f, p->data, value) == DC_OK;
}

static bool put_series(struct payload *p, const char *name, const uint16_t *values, size_t size)
{
	const struct dc_field *f = dc_field_find(p->topic, name);

	if (!f || f->type != DC_U16S || f->size != size) {
		return false;
	}
	memcpy((uint8_t *)p->data + f->offset, values, size);
	return true;
}

/* The hours and the days of someone who walks, on the page's own topics, so that its bars are drawn
 * on a board that counts nothing, too. The page makes them of the history again the next time it is
 * opened, and with the next minute where nobody has set the clock */
static int walk(void)
{
	static const uint16_t by_hour[24] = { [7] = 420,   [8] = 1830, [9] = 610,  [10] = 90,
					      [12] = 1120, [15] = 480, [18] = 1490 };
	static const uint16_t before[7] = { 8210, 6430, 11870, 4020, 9640, 7350 };
	static const uint16_t last[7] = { [6] = 6040 };
	struct payload p;
	bool ok = blank(&p, HOURS) && put_series(&p, "values", by_hour, sizeof(by_hour)) &&
		  put(&p, "full", 2000) && put(&p, "half", 1000) && put(&p, "from", 8) &&
		  put(&p, "to", 9) && put(&p, "state", WALKED) &&
		  dc_publish(p.topic, p.data, p.topic->size) == DC_OK;

	ok = ok && blank(&p, DAYS) && put_series(&p, "before", before, sizeof(before)) &&
	     put_series(&p, "today", last, sizeof(last)) && put(&p, "full", 11870) &&
	     put(&p, "goal", 8000) && put(&p, "mean", 7920) && put(&p, "day0", 5) &&
	     put(&p, "day1", 6) && put(&p, "day2", 0) && put(&p, "day3", 1) && put(&p, "day4", 2) &&
	     put(&p, "day5", 3) && put(&p, "day6", 4) && put(&p, "state", WALKED) &&
	     dc_publish(p.topic, p.data, p.topic->size) == DC_OK;
	return ok ? 0 : -EIO;
}

/* ---------------------------------------------------------------- Breathe */

/* The state of a session (wm/breathe/breathe.c) */
enum {
	READY,
	RUNNING,
	OVER
};

/* When the one watched began, by osal_time_ms() */
static uint32_t s_session;

static int session(const char *field)
{
	return field_of("breathe", 0, field);
}

static bool running(void)
{
	return session("state") == RUNNING;
}

/* It has begun, over the one minute there is to begin with, and tells what to do */
static bool began(char *note, size_t size)
{
	s_session = (uint32_t)session("start");
	snprintk(note, size, "%d min, %d left, %u missing", session("length"), session("left"),
		 ws_missing());
	return all_drawn() && running() && session("length") == 1 && seen("word") && seen("left") &&
	       translated();
}

/* BREATHS are over and the next one has been breathed in: the flower stands still for a moment, and
 * the rhythm for as long as breathing out takes */
static bool breathed(void)
{
	struct breath b;

	breath_at(&b, osal_time_ms() - s_session, 1);
	return b.done >= BREATHS && b.phase == BREATH_OUT;
}

/* It is the same session still, by its start */
static bool goes_on(char *note, size_t size)
{
	snprintk(note, size, "%u ms in, %u missing", osal_time_ms() - s_session, ws_missing());
	return all_drawn() && running() && (uint32_t)session("start") == s_session;
}

/* And its page tells what to do */
static bool breathes(char *note, size_t size)
{
	return goes_on(note, size) && seen("word") && translated();
}

/* A touch of the page, which brings the button that ends the session, and a tap on that */
static int end_session(void)
{
	static const struct contact page[] = { { 0, 205, 150, true }, { 60, 205, 150, false } };
	static struct contact button[] = { { .at = 0, .down = true }, { .at = 60 } };
	static enum {
		TOUCH,
		WAIT,
		TAP
	} stage;
	lv_obj_t *end;
	lv_area_t a;
	int rc;

	switch (stage) {
	case TOUCH:
		rc = touch(page, ARRAY_SIZE(page));
		if (rc) {
			return rc;
		}
		stage = WAIT;
		return 1;
	case WAIT:
		end = on_screen("end");
		if (!end) {
			return 1;
		}
		lv_obj_get_coords(end, &a);
		button[0].x = button[1].x = (int16_t)((a.x1 + a.x2) / 2);
		button[0].y = button[1].y = (int16_t)((a.y1 + a.y2) / 2);
		stage = TAP;
		return 1;
	default:
		rc = touch(button, ARRAY_SIZE(button));
		if (rc <= 0) {
			stage = TOUCH;
		}
		return rc;
	}
}

static bool over(void)
{
	return session("state") == OVER;
}

/* What there is to tell of it: the seconds it had, no whole minute */
static bool told(char *note, size_t size)
{
	int seconds = session("done_seconds");

	snprintk(note, size, "%d s, %d breaths, %u missing", seconds, session("breaths"),
		 ws_missing());
	return all_drawn() && !session("done_minutes") && seconds >= 20 &&
	       session("breaths") >= BREATHS && seen("done") && seen("seconds") && translated();
}

/* ---------------------------------------------------------------- the alerts */

/* When the one followed came up, by osal_time_ms() */
static uint32_t s_shown;

/* Have the watch get dark by itself, soon */
static int soon_dark(void)
{
	return set_timeout(SOON_S);
}

/* An event of the health service's, once the light it brings lasts for longer than the alert, and
 * the alert up: from then on its time counts */
static int event(const struct dc_topic *topic, const void *data)
{
	static bool told_of;
	int rc;

	if (!told_of) {
		rc = set_timeout(LATER_S);
		if (rc) {
			return rc;
		}
		told_of = true;
		return dc_publish(topic, data, topic->size) == DC_OK ? 1 : -EIO;
	}
	if (!text_over("line")) {
		return 1;
	}
	told_of = false;
	s_shown = osal_time_ms();
	return 0;
}

static int sat(void)
{
	static const struct dc_health_sat hour = { .minutes = 60 };

	return event(&dc_health_sat, &hour);
}

static int goal(void)
{
	static const struct dc_health_goal reached = { .steps = 10000 };

	return event(&dc_health_goal, &reached);
}

static bool alert_gone(void)
{
	return !text_over("line");
}

static bool sat_told(char *note, size_t size)
{
	return says("line", "1 hour without a walk", "已经坐了 1 小时", note, size);
}

static bool goal_told(char *note, size_t size)
{
	return says("line", "10,000 steps today", "今天走了 10,000 步", note, size);
}

/* Nobody answered it, and it went by itself in its time */
static bool went(char *note, size_t size)
{
	uint32_t ms = osal_time_ms() - s_shown;

	snprintk(note, size, "gone after %u ms", ms);
	return ms + ALERT_SLACK_MS >= ALERT_SHOWN_MS && ms <= ALERT_SHOWN_MS + ALERT_SLACK_MS;
}

/* ---------------------------------------------------------------- staging */

/* What the pages have held in staging at most since the boot, of how much; none failed to load */
static bool staged(char *note, size_t size)
{
	struct gui_preload_stats stats;

	gui_preload_stats(&stats);
	snprintk(note, size, "staged %u of %u, %u failed", (unsigned int)stats.peak,
		 CONFIG_JANUS_PRELOAD_KB * 1024, stats.failures + stats.glyph_errors);
	return !stats.failures && !stats.glyph_errors;
}

/* ---------------------------------------------------------------- the launcher's icons */

static bool face_icon(int *x, int *y)
{
	return ws_launcher_icon(NULL, x, y);
}

static bool settings_icon(int *x, int *y)
{
	return ws_launcher_icon(WS_SETTINGS, x, y);
}

static bool steps_icon(int *x, int *y)
{
	return ws_launcher_icon("steps", x, y);
}

static bool breathe_icon(int *x, int *y)
{
	return ws_launcher_icon("breathe", x, y);
}

/* ---------------------------------------------------------------- the rows */

/* The launcher at rest, with the icon of what it was left for last in the middle, or the face's as
 * it opens from that, and nothing missing */
static bool rests_with(const char *name, char *note, size_t size)
{
	bool drawn = all_drawn();

	return ws_launcher_rests(name, note, size) && drawn;
}

static bool at_face(char *note, size_t size)
{
	return rests_with(NULL, note, size);
}

static bool at_settings(char *note, size_t size)
{
	return rests_with(WS_SETTINGS, note, size);
}

static bool at_steps(char *note, size_t size)
{
	return rests_with("steps", note, size);
}

static bool at_breathe(char *note, size_t size)
{
	return rests_with("breathe", note, size);
}

/* The control center after a side press, which the layer on top leaves: over the destination in
 * front, with so many pages open over that one's own */
#define CENTER(what_, front_, depth_, check_, ...) \
	{ .what = what_ ": side key",              \
	  .event = WS_SIDE_PRESS,                  \
	  .layer = "control",                      \
	  .front = (front_),                       \
	  .depth = (depth_),                       \
	  .target = "list",                        \
	  .until = center_up,                      \
	  .check = (check_),                       \
	  __VA_ARGS__ }

/* What is under it after an event that has it go down, taken by taker_: the rest tells where that
 * was */
#define UNDER(what_, event_, taker_, layer_, front_, ...) \
	{ .what = (what_),                                \
	  .event = (event_),                              \
	  .taker = (taker_),                              \
	  .layer = (layer_),                              \
	  .front = (front_),                              \
	  .until = center_gone,                           \
	  __VA_ARGS__ }

/* The center over the face, its buttons or a page of it */
#define IN_CENTER(what_, event_, layer_, target_, check_, ...) \
	{ .what = (what_),                                     \
	  .event = (event_),                                   \
	  .layer = (layer_),                                   \
	  .front = ws_none,                                    \
	  .target = (target_),                                 \
	  .check = (check_),                                   \
	  __VA_ARGS__ }

/* The page of a destination that the launcher opened */
#define IN_APP(what_, event_, name_, target_, value_, check_, ...) \
	{ .what = (what_),                                         \
	  .event = (event_),                                       \
	  .layer = "launched",                                     \
	  .front = (name_),                                        \
	  .target = (target_),                                     \
	  .value = (value_),                                       \
	  .check = (check_),                                       \
	  __VA_ARGS__ }

/* One after a tap on its icon in the launcher */
#define OPEN_APP(what_, icon_, name_, title_, target_, value_, check_, ...)                    \
	IN_APP(what_, WS_TAP, name_, target_, value_, check_, .at = (icon_), .label = "title", \
	       .text = (title_), __VA_ARGS__)

/* The launcher, after a press that the layer on top takes */
#define TO_LAUNCHER(what_, taker_, check_) \
	{ .what = (what_),                 \
	  .event = WS_PRESS,               \
	  .taker = (taker_),               \
	  .layer = "launcher",             \
	  .front = ws_none,                \
	  .check = (check_) }

/* The part of Steps that so many parts of a turn bring */
#define STEPS_TURN(what_, parts_, part_, check_)                                           \
	IN_APP(what_, WS_TURN, "steps", "pages", (part_) * STEPS_PART * LIST_STEP, check_, \
	       .contacts = WS_DETENTS((parts_) * STEPS_PART), .taker = "launched",         \
	       .pulse = "detent", .several = true)

/* A page of Settings, so many deep */
#define SETTING(what_, event_, depth_, target_, title_, ...) \
	{ .what = (what_),                                   \
	  .event = (event_),                                 \
	  .layer = "app",                                    \
	  .front = "preferences",                            \
	  .depth = (depth_),                                 \
	  .target = (target_),                               \
	  .label = "title",                                  \
	  .text = (title_),                                  \
	  .check = text_drawn,                               \
	  __VA_ARGS__ }

/* About, the one that the center comes over, itself over General */
#define ABOUT(what_, event_, title_, value_, ...) \
	SETTING(what_, event_, 2, "list", title_, .value = (value_), __VA_ARGS__)

/* A turn past the end of a list, which is felt last, and from where it comes back */
#define PAST_THE_END(taker_) \
	.contacts = WS_DETENTS(40), .taker = (taker_), .pulse = "edge", .several = true

/* Settings' root at the end of its list, where a page that closes leaves it */
#define ROOT_END(what_, event_, settings_, ...)                                       \
	IN_APP(what_, event_, "preferences", "list", 0, text_drawn, .from_end = true, \
	       .label = "title", .text = (settings_), __VA_ARGS__)

/* The rows of a part of the day in a language, whose name begins each; the others are the titles of
 * its pages in that language.
 *
 * The center over the face, and the ways out of it */
#define WAYS_OUT(l_)                                                                    \
	CENTER(l_ " face", ws_none, 0, none_missing),                                   \
		UNDER(l_ " side key again", WS_SIDE_PRESS, "control", "root", ws_none), \
		CENTER(l_ " face", ws_none, 0, none_missing),                           \
		UNDER(l_ " crown press", WS_PRESS, "control", "root", ws_none),         \
		CENTER(l_ " face", ws_none, 0, none_missing),                           \
		UNDER(l_ " pull down", WS_ACTION, NULL, "root", ws_none, .action = pull)

/* What its buttons do: Do Not Disturb for an hour, by the page with the ways to turn it on, and off
 * again; vibration, which is felt as it comes back; and those of before. The last one leaves for
 * Settings */
#define BUTTONS(l_, quiet_, brightness_, settings_)                                                \
	CENTER(l_ " face", ws_none, 0, none_missing),                                              \
		IN_CENTER(l_ " tap quiet", WS_TAP, "control_quiet", NULL, text_drawn,              \
			  .id = "quiet", .label = "title", .text = (quiet_)),                      \
		IN_CENTER(l_ " tap for an hour", WS_TAP, "control", "list", quiet_until,           \
			  .id = "way0", .until = is_quiet),                                        \
		IN_CENTER(l_ " tap quiet again", WS_TAP, "control", "list", quiet_no_more,         \
			  .id = "quiet", .until = quiet_off),                                      \
		IN_CENTER(l_ " tap vibration", WS_TAP, "control", "list", none_missing,            \
			  .id = "vibration", .until = still_motor),                                \
		IN_CENTER(l_ " tap vibration again", WS_TAP, "control", "list", none_missing,      \
			  .id = "vibration", .pulse = "alert", .until = vibrates),                 \
		IN_CENTER(l_ " tap find phone", WS_TAP, "control", "list", no_phone, .id = "find", \
			  .until = notice_up),                                                     \
		IN_CENTER(l_ " tap brightness", WS_TAP, "control_brightness", "level",             \
			  bar_as_found, .id = "brightness", .any_value = true, .label = "title",   \
			  .text = (brightness_)),                                                  \
		IN_CENTER(l_ " brighter", WS_TURN, "control_brightness", "level", bar_brighter,    \
			  .contacts = WS_DETENTS(BAR_TURNS), .taker = "control_brightness",        \
			  .any_value = true, .pulse = "detent", .several = true,                   \
			  .until = is_brighter),                                                   \
		IN_CENTER(l_ " darker", WS_TURN, "control_brightness", "level", bar_as_found,      \
			  .contacts = WS_DETENTS(-BAR_TURNS), .taker = "control_brightness",       \
			  .any_value = true, .pulse = "detent", .several = true,                   \
			  .until = is_as_found),                                                   \
		IN_CENTER(l_ " brightness press", WS_PRESS, "control", "list", none_missing,       \
			  .taker = "control_brightness"),                                          \
		IN_CENTER(l_ " tap light", WS_TAP, "control_light", NULL, light_on,                \
			  .id = "light"),                                                          \
		IN_CENTER(l_ " light side key", WS_SIDE_PRESS, "control", "list", light_off,       \
			  .taker = "control_light"),                                               \
		UNDER(l_ " tap settings", WS_TAP, NULL, "launched", "preferences",                 \
		      .id = "settings", .target = "list", .label = "title", .text = (settings_),   \
		      .check = text_drawn)

/* A page of Settings, which is where it was after the center has been over it */
#define OVER_ABOUT(l_, settings_, general_, about_)                                               \
	ROOT_END(l_ " settings turn +40", WS_TURN, settings_, PAST_THE_END("launched")),          \
		SETTING(l_ " tap general", WS_TAP, 1, "list", general_, .id = "general"),         \
		ABOUT(l_ " tap about", WS_TAP, about_, 0, .id = "about"),                         \
		ABOUT(l_ " about turn +1", WS_TURN, about_, LIST_STEP, .contacts = WS_DETENTS(1), \
		      .taker = "app", .pulse = "detent"),                                         \
		CENTER(l_ " about", "preferences", 2, none_missing),                              \
		ABOUT(l_ " about again", WS_SIDE_PRESS, about_, LIST_STEP, .taker = "control",    \
		      .until = center_gone),                                                      \
		TO_LAUNCHER(l_ " about press", "app", at_settings)

/* The launcher, which is as it was, and Settings from there */
#define OVER_LAUNCHER(l_, settings_)                                                         \
	CENTER(l_ " launcher", ws_none, 0, none_missing),                                    \
		UNDER(l_ " launcher again", WS_SIDE_PRESS, "control", "launcher", ws_none,   \
		      .check = at_settings),                                                 \
		OPEN_APP(l_ " settings", settings_icon, "preferences", settings_, "list", 0, \
			 text_drawn),                                                        \
		TO_LAUNCHER(l_ " settings press", "launched", at_settings)

/* Steps with what the watch has counted, a part at a time, and back with a week made up */
#define PAGES_OF_STEPS(l_, steps_)                                                                 \
	OPEN_APP(l_ " steps", steps_icon, "steps", steps_, "pages", 0, today,                      \
		 .until = today_shown),                                                            \
		STEPS_TURN(l_ " hours", 1, 1, hours),                                              \
		CENTER(l_ " hours", "steps", 0, none_missing),                                     \
		UNDER(l_ " hours again", WS_SIDE_PRESS, "control", "launched", "steps",            \
		      .target = "pages", .value = STEPS_PART * LIST_STEP, .check = hours),         \
		STEPS_TURN(l_ " days", 1, 2, days),                                                \
		IN_APP(l_ " days walked", WS_ACTION, "steps", "pages", 2 * STEPS_PART * LIST_STEP, \
		       days, .action = walk),                                                      \
		STEPS_TURN(l_ " hours walked", -1, 1, hours),                                      \
		STEPS_TURN(l_ " today", -1, 0, today),                                             \
		TO_LAUNCHER(l_ " steps press", "launched", at_steps)

/* A session of Breathe with each tap of its rhythm up to the third breath out, and the center over
 * it. A window after that may last into the fourth breath */
#define SESSION(l_, breathe_)                                                                      \
	OPEN_APP(l_ " breathe", breathe_icon, "breathe", breathe_, "minutes", 1, text_drawn),      \
		IN_APP(l_ " tap start", WS_TAP, "breathe", NULL, 0, began, .id = "start",          \
		       .until = running),                                                          \
		IN_APP(l_ " breathing", WS_NOTHING, "breathe", NULL, 0, breathes,                  \
		       .until = breathed, .settle_ms = 30000,                                      \
		       .score = (BREATHS + 1) * BREATH_TAPS, .score_ms = TAP_MS),                  \
		CENTER(l_ " breathing", "breathe", 0, goes_on, .score = WS_ANY,                    \
		       .score_ms = TAP_MS),                                                        \
		UNDER(l_ " breathing again", WS_SIDE_PRESS, "control", "launched", "breathe",      \
		      .settle_ms = 10000, .score = WS_ANY, .score_ms = TAP_MS, .check = breathes), \
		IN_APP(l_ " end", WS_ACTION, "breathe", NULL, 0, told, .action = end_session,      \
		       .until = over, .score = WS_ANY, .score_ms = TAP_MS),                        \
		IN_APP(l_ " tap ok", WS_TAP, "breathe", "minutes", 1, text_drawn, .id = "ok",      \
		       .label = "title", .text = (breathe_)),                                      \
		TO_LAUNCHER(l_ " breathe press", "launched", at_breathe)

/* What the health service has to say while nobody looks: it lights the screen, is felt once and
 * goes by itself */
#define ALERT(name_, action_, check_)                                                             \
	{ .what = name_ ": dark",                                                                 \
	  .event = WS_ACTION,                                                                     \
	  .action = soon_dark,                                                                    \
	  .layer = "root",                                                                        \
	  .front = ws_none,                                                                       \
	  .panel = WS_DARK,                                                                       \
	  .settle_ms = 15000 },                                                                   \
		{ .what = name_ " comes",                                                         \
		  .event = WS_ACTION,                                                             \
		  .action = (action_),                                                            \
		  .layer = "alert",                                                               \
		  .front = ws_none,                                                               \
		  .pulse = "alert",                                                               \
		  .settle_ms = 5000,                                                              \
		  .check = (check_) },                                                            \
	{                                                                                         \
		.what = name_ " goes", .event = WS_NOTHING, .until = alert_gone, .layer = "root", \
		.front = ws_none, .settle_ms = 13000, .check = went                               \
	}

/* The face, in the language that set_ sets, or after what check_ asks for besides */
#define FACE(what_, event_, check_, ...) \
	{ .what = (what_),               \
	  .event = (event_),             \
	  .layer = "root",               \
	  .front = ws_none,              \
	  .check = (check_),             \
	  __VA_ARGS__ }

/* The whole day, from the face to the face */
#define DAY(l_, set_, settings_, general_, about_, quiet_, brightness_, steps_, breathe_)  \
	FACE(l_ " face", WS_ACTION, text_drawn, .action = (set_), .until = translated),    \
		WAYS_OUT(l_), BUTTONS(l_, quiet_, brightness_, settings_),                 \
		OVER_ABOUT(l_, settings_, general_, about_), OVER_LAUNCHER(l_, settings_), \
		PAGES_OF_STEPS(l_, steps_), SESSION(l_, breathe_),                         \
		FACE(l_ " tap face", WS_TAP, text_drawn, .at = face_icon),                 \
		ALERT(l_ " sat", sat, sat_told), ALERT(l_ " goal", goal, goal_told)

/* Do Not Disturb, the pages at the end of Settings' list and those under them, Health with the
 * reminder among them, also from the face to the face: each opened by its row and left by its
 * chevron, the time of the day by Cancel. from_ is the title of that one */
#define PAGES_OF_SETTINGS(l_, settings_, display_, timeout_, vibration_, quiet_, from_, health_, \
			  sit_, interval_)                                                       \
	TO_LAUNCHER(l_ " face press", "root", at_face),                                          \
		OPEN_APP(l_ " settings", settings_icon, "preferences", settings_, "list", 0,     \
			 text_drawn),                                                            \
		SETTING(l_ " tap quiet", WS_TAP, 1, "list", quiet_, .id = "quiet"),              \
		SETTING(l_ " tap off", WS_TAP, 2, "list", quiet_, .id = "now_off"),              \
		SETTING(l_ " ways back", WS_TAP, 1, "list", quiet_, .id = "back"),               \
		SETTING(l_ " quiet turn +40", WS_TURN, 1, "list", quiet_, .from_end = true,      \
			PAST_THE_END("app")),                                                    \
		SETTING(l_ " tap from", WS_TAP, 2, "hour", from_, .id = "from",                  \
			.any_value = true),                                                      \
		SETTING(l_ " tap cancel", WS_TAP, 1, "list", quiet_, .id = "cancel",             \
			.from_end = true),                                                       \
		IN_APP(l_ " quiet back", WS_TAP, "preferences", "list", 0, text_drawn,           \
		       .id = "back", .label = "title", .text = (settings_)),                     \
		ROOT_END(l_ " settings turn +40", WS_TURN, settings_, PAST_THE_END("launched")), \
		SETTING(l_ " tap display", WS_TAP, 1, "level", display_, .id = "display",        \
			.any_value = true),                                                      \
		SETTING(l_ " tap timeout", WS_TAP, 2, "list", timeout_, .id = "timeout"),        \
		SETTING(l_ " timeout back", WS_TAP, 1, "level", display_, .id = "back",          \
			.any_value = true),                                                      \
		ROOT_END(l_ " display back", WS_TAP, settings_, .id = "back"),                   \
		SETTING(l_ " tap vibration", WS_TAP, 1, "list", vibration_, .id = "vibration"),  \
		ROOT_END(l_ " vibration back", WS_TAP, settings_, .id = "back"),                 \
		SETTING(l_ " tap health", WS_TAP, 1, "list", health_, .id = "health"),           \
		SETTING(l_ " tap sit", WS_TAP, 2, "list", sit_, .id = "sit"),                    \
		SETTING(l_ " tap interval", WS_TAP, 3, "list", interval_, .id = "interval"),     \
		SETTING(l_ " interval back", WS_TAP, 2, "list", sit_, .id = "back"),             \
		SETTING(l_ " sit back", WS_TAP, 1, "list", health_, .id = "back"),               \
		ROOT_END(l_ " health back", WS_TAP, settings_, .id = "back"),                    \
		TO_LAUNCHER(l_ " settings press", "launched", at_settings),                      \
		FACE(l_ " tap face", WS_TAP, text_drawn, .at = face_icon),                       \
		FACE(l_ " staging", WS_NOTHING, staged)

static const struct ws_step s_steps[] = {
	TO_LAUNCHER("face crown press", "root", at_face),
	{ .what = "launcher crown press",
	  .event = WS_PRESS,
	  .taker = "launcher",
	  .layer = "root",
	  .front = ws_none },
	DAY("en", english, "Settings", "General", "About", "Do Not Disturb", "Brightness", "Steps",
	    "Breathe"),
	PAGES_OF_SETTINGS("en", "Settings", "Display", "Screen Off", "Vibration", "Do Not Disturb",
			  "From", "Health", "Get Up", "After"),
	DAY("zh", chinese, "设置", "通用", "关于", "勿扰", "亮度", "步数", "呼吸"),
	PAGES_OF_SETTINGS("zh", "设置", "显示与亮度", "自动熄屏", "振动", "勿扰", "开始", "健康",
			  "久坐提醒", "久坐时长"),
};

const struct ws_test ws_table = {
	.name = "daily pages test",
	.steps = s_steps,
	.nsteps = ARRAY_SIZE(s_steps),
	.finish = put_back,
	.total_ms = 300000,
};
