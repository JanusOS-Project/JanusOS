// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * wm tests: Now Playing (wm/music/). First the position alone, with a clock that the test moves.
 * Then the page over the root, with the test in the place of the companion: it publishes
 * phone/music and phone/cover, gives a cover's bytes, and takes the commands, on an executor that
 * it runs. What it says and does not say decides what is seen, how much is drawn, what the phone is
 * asked for and when, which pictures there are, and what a launch shows first.
 */
#include "harness.h"
#include "panel.h"
#include "settings_pages.h"

#include "../gui/jpegs.h"
#include "datacenter/datacenter.h"
#include "datacenter/fields.h"
#include "datacenter/topics/phone.h"
#include "datacenter/topics/system.h"
#include "gui/gui.h"
#include "gui/still.h"
#include "gui/transition.h"
#include "music/music.h"
#include "music/position.h"
#include "need/need.h"
#include "osal/mem.h"
#include "wm/input.h"
#include "wm/navigation.h"
#include "wm/page_manager.h"

#include <stdlib.h>
#include <string.h>

#define COMMANDS 64
/* As music.c and cover.c have them */
#define GAP_MS	  100
#define REST_MS	  1000
#define SETTLE_MS 2000
#define WAIT_MS	  3000

/* ---------------------------------------------------------------- the position alone */

static struct dc_phone_music track_of(uint32_t position, uint32_t duration, uint32_t at,
				      uint16_t rate)
{
	return (struct dc_phone_music){ .state = DC_MUSIC_TRACK,
					.playing = 1,
					.rate_percent = rate,
					.position_ms = position,
					.duration_ms = duration,
					.at_ms = at };
}

static void time_is(uint32_t seconds, const char *text, unsigned int line)
{
	char is[12];

	position_text(is, sizeof(is), seconds);
	if (strcmp(is, text)) {
		printf("  FAIL %s:%u: %s, and not %s\n", __FILE__, line, is, text);
		test_failures++;
	}
}

void test_music_position(void)
{
	struct dc_phone_music m = track_of(61200, 180000, 5000, 100);
	uint32_t now, seconds = 0;

	/* On from the moment it was given for, also from one still to come */
	CHECK_EQ(position_at(&m, 5000), 61200);
	CHECK_EQ(position_at(&m, 5799), 61999);
	CHECK_EQ(position_at(&m, 5800), 62000);
	CHECK_EQ(position_at(&m, 4000), 61200);
	CHECK_EQ(position_next(&m, 5000), 800);
	CHECK_EQ(position_next(&m, 5800), 1000);
	CHECK_EQ(position_next(&m, 4000), 1800);
	/* To the end and no farther, with nothing to wait for there */
	CHECK_EQ(position_at(&m, 5000 + 118800), 180000);
	CHECK_EQ(position_at(&m, 5000 + 500000), 180000);
	CHECK_EQ(position_next(&m, 5000 + 118800), 0);
	CHECK_EQ(position_next(&m, 5000 + 118300), 500);
	m.duration_ms = 180400;
	CHECK_EQ(position_next(&m, 5000 + 118800), 0);
	/* Over the wrap of the uptime */
	m = track_of(1000, 180000, UINT32_MAX - 499, 100);
	CHECK_EQ(position_at(&m, 500), 2000);
	CHECK_EQ(position_next(&m, 100), 400);
	/* Half as fast again: every whole second is met, and none twice */
	m = track_of(0, 60000, 0, 150);
	for (now = 0; position_next(&m, now) != 0; now += position_next(&m, now)) {
		CHECK_EQ(position_at(&m, now) / 1000, seconds);
		seconds++;
	}
	CHECK_EQ(seconds, 60);
	/* It stands while it is paused, and at a rate of 0 */
	m = track_of(7000, 60000, 0, 0);
	CHECK_EQ(position_at(&m, 9999), 7000);
	CHECK_EQ(position_next(&m, 9999), 0);
	m = track_of(7000, 60000, 0, 100);
	m.playing = 0;
	CHECK_EQ(position_at(&m, 9999), 7000);
	CHECK_EQ(position_next(&m, 9999), 0);
	/* Without an end it goes on */
	m = track_of(7000, 0, 0, 100);
	CHECK_EQ(position_at(&m, 4000000), 4007000);
	CHECK_EQ(position_next(&m, 4000000), 1000);

	time_is(0, "0:00", __LINE__);
	time_is(67, "1:07", __LINE__);
	time_is(754, "12:34", __LINE__);
	time_is(3599, "59:59", __LINE__);
	time_is(3723, "1:02:03", __LINE__);
	time_is(UINT32_MAX / 1000, "1193:02:47", __LINE__);
}

/* ---------------------------------------------------------------- the companion's side */

static dc_exec_t s_ex;
static struct dc_phone_music s_music;
/* The cover the watch has, whose bytes there are */
static uint32_t s_cover;
static struct pm_page *s_base;
static lv_obj_t *s_page;

/* What the phone was asked for, and what it answers: s_phone.answer, or nothing yet */
static struct {
	struct dc_phone_music_ctl ctl[COMMANDS];
	uint32_t at[COMMANDS];
	unsigned int n;
	/* A volume is taken at once, whatever is still open */
	dc_call_t open;
	bool silent;
	int answer;
	/* Followed now, and how often that was said */
	int follow;
	unsigned int follows;
} s_phone;

/* The values of music/player there have been */
static unsigned int s_published;

static void kick(void *user)
{
	(void)user;
}

static void on_ctl(dc_call_t call, const void *args, void *user)
{
	(void)user;
	if (s_phone.n < COMMANDS) {
		s_phone.at[s_phone.n] = osal_time_ms();
		s_phone.ctl[s_phone.n++] = *(const struct dc_phone_music_ctl *)args;
	}
	if (s_phone.silent && s_phone.ctl[s_phone.n - 1].action != DC_MUSIC_VOLUME)
		s_phone.open = call;
	else
		dc_reply(call, s_phone.answer, NULL);
}

static void on_follow(dc_call_t call, const void *args, void *user)
{
	(void)user;
	s_phone.follow = ((const struct dc_phone_music_follow *)args)->on;
	s_phone.follows++;
	dc_reply(call, DC_OK, NULL);
}

static void on_player(const struct dc_topic *topic, const void *data, void *user)
{
	(void)topic;
	(void)data;
	(void)user;
	s_published++;
}

/* By its number: 1 and 3 are pictures, 2 is the half of one. In pieces, as from flash */
static const uint8_t *bytes_of(uint32_t id, uint32_t *size)
{
	*size = id == 1 ? sizeof(jpeg_444) : id == 2 ? sizeof(jpeg_444) / 2 : sizeof(jpeg_gray);
	return id == 3 ? jpeg_gray : jpeg_444;
}

/* The reader of this cover waits with its first piece, or its last one, until the test goes on */
static struct {
	uint32_t id;
	bool last;
	osal_sem_t there, go;
} s_hold;

static int cover_read(const void *key, void *buf, size_t size, size_t *len, void *user)
{
	const struct dc_phone_cover_at *at = key;
	uint32_t all;
	const uint8_t *data = bytes_of(at->id, &all);

	(void)user;
	if (at->id != s_cover)
		return DC_ENODATA;
	if (at->offset > all)
		return DC_EINVAL;
	*len = LV_MIN3(size, all - at->offset, 256);
	memcpy(buf, data + at->offset, *len);
	if (at->id == s_hold.id && (!s_hold.last || at->offset + *len == all)) {
		s_hold.id = 0;
		osal_sem_post(s_hold.there);
		osal_sem_wait(s_hold.go, OSAL_WAIT_FOREVER);
	}
	return DC_OK;
}

static void turn(uint32_t ms)
{
	uint32_t from = osal_time_ms();

	do {
		run_for(5);
		dc_exec_run(s_ex);
	} while (osal_time_ms() - from < ms);
}

/* The phone's word, as of now */
static void says(void)
{
	s_music.at_ms = osal_time_ms();
	CHECK_EQ(dc_publish(&dc_phone_music, &s_music, sizeof(s_music)), DC_OK);
	turn(10);
}

static void cover_comes(uint32_t id)
{
	struct dc_phone_cover cover = { .id = id };

	if (id != 0)
		(void)bytes_of(id, &cover.size);
	s_cover = id;
	CHECK_EQ(dc_publish(&dc_phone_cover, &cover, sizeof(cover)), DC_OK);
}

static void screen(uint8_t state)
{
	const struct dc_system_screen s = { .state = state };

	/* As wm/display.c has it: the gui is dark first, and lit last */
	if (state != DC_SCREEN_ON)
		gui_set_dark(true);
	CHECK_EQ(dc_publish(&dc_system_screen, &s, sizeof(s)), DC_OK);
	if (state == DC_SCREEN_ON)
		gui_set_dark(false);
	turn(10);
}

static void track(const char *title, uint32_t cover)
{
	s_music = track_of(84000, 240000, 0, 100);
	s_music.can_next = s_music.can_prev = s_music.can_volume = 1;
	s_music.volume = 60;
	s_music.cover = cover;
	strcpy(s_music.title, title);
	strcpy(s_music.artist, "Sam Lee");
}

/* ---------------------------------------------------------------- what is seen */

static int32_t player(const char *name)
{
	const struct dc_topic *topic = music_desc.topics[0];
	uint8_t value[64] = { 0 };
	int32_t is = INT32_MIN;

	CHECK(topic->size <= sizeof(value) && dc_read(topic, value, topic->size) == DC_OK);
	for (size_t i = 0; i < topic->nfields; i++)
		if (!strcmp(topic->fields[i].name, name))
			memcpy(&is, value + topic->fields[i].offset, sizeof(is));
	CHECK(is != INT32_MIN);
	return is;
}

static void reads(const char *name, const char *text, unsigned int line)
{
	lv_obj_t *obj = part(s_page, name);

	if (obj && strcmp(lv_label_get_text(obj), text)) {
		printf("  FAIL %s:%u: %s is %s\n", __FILE__, line, name, lv_label_get_text(obj));
		test_failures++;
	}
}

/* The same text, wherever its lines are broken */
static bool same(const char *is, const char *text)
{
	for (; *is || *text; is++) {
		if (*is == '\n')
			continue;
		if (*is != *text++)
			return false;
	}
	return true;
}

struct text_find {
	const char *text;
	bool found;
};

static lv_obj_tree_walk_res_t find_text(lv_obj_t *obj, void *user)
{
	struct text_find *f = user;

	if (lv_obj_is_hidden(obj))
		return LV_OBJ_TREE_WALK_SKIP_CHILDREN;
	if (lv_obj_check_type(obj, &lv_label_class) && same(lv_label_get_text(obj), f->text))
		f->found = true;
	return LV_OBJ_TREE_WALK_NEXT;
}

/* Whether that text is on the page, in nothing that is hidden */
static bool there(const char *text)
{
	struct text_find f = { .text = text };

	lv_obj_tree_walk(s_page, find_text, &f);
	return f.found;
}

/* The page has a pause button, or a play button */
static bool pauses(void)
{
	lv_obj_t *toggle = part(s_page, "toggle");
	lv_opa_t play = lv_obj_get_style_opa(lv_obj_get_child(toggle, 0), LV_PART_MAIN);
	lv_opa_t pause = lv_obj_get_style_opa(lv_obj_get_child(toggle, 1), LV_PART_MAIN);

	CHECK_EQ(play + pause, LV_OPA_COVER);
	return pause == LV_OPA_COVER;
}

static const lv_draw_buf_t *picture(void)
{
	return lv_image_get_src(part(s_page, "cover"));
}

static const lv_draw_buf_t *ground(void)
{
	return lv_image_get_src(part(s_page, "ground"));
}

/* The colour in the middle of a quarter of the cover, as 0xrrggbb with the high bits alone */
static uint32_t quarter(int right, int down)
{
	const lv_draw_buf_t *p = picture();
	uint16_t c;

	if (p == NULL)
		return UINT32_MAX;
	c = ((const uint16_t *)p->data)[(down ? 126 : 42) * p->header.w + (right ? 126 : 42)];
	return (uint32_t)((c >> 14 & 2) << 16 | (c >> 9 & 2) << 8 | (c >> 3 & 2));
}

enum shown {
	NONE,
	COVER,
	GRAY,
	NOTE,
};

/* Which picture there is: cover 1, red and green over blue and yellow, cover 3, or the note */
static enum shown shown(void)
{
	if (picture() == NULL)
		return NONE;
	if (ground() == NULL)
		return NOTE;
	return quarter(0, 0) == 0x020000 && quarter(1, 0) == 0x000200 &&
			       quarter(0, 1) == 0x000002 && quarter(1, 1) == 0x020200 ?
		       COVER :
		       GRAY;
}

/* That picture within so long */
static void comes(enum shown what, uint32_t ms, unsigned int line)
{
	uint32_t from = osal_time_ms();

	while (shown() != what && osal_time_ms() - from < ms)
		turn(5);
	if (shown() != what) {
		printf("  FAIL %s:%u: picture %d, not %d\n", __FILE__, line, shown(), what);
		test_failures++;
	}
}

static unsigned int s_frames;

static void count_frame(void)
{
	s_frames++;
}

/* ---------------------------------------------------------------- the checks */

/* What the phone can do, which decides whether the page says that it is gone */
static void offers(uint8_t media)
{
	const struct dc_phone_features f = { .media = media };

	CHECK_EQ(dc_publish(&dc_phone_features, &f, sizeof(f)), DC_OK);
	turn(10);
}

static void texts(void)
{
	static const struct {
		uint8_t state;
		const char *en, *zh;
	} states[] = {
		{ DC_MUSIC_NO_PHONE, "Your phone is not nearby", "手机不在附近" },
		{ DC_MUSIC_NOT_ALLOWED, "Allow access to music in the Janus app",
		  "请在手机的 Janus 中允许访问音乐" },
		{ DC_MUSIC_NOTHING, "Nothing is playing", "没有正在播放的内容" },
	};

	for (size_t i = 0; i < DC_ARRAY_SIZE(states); i++) {
		offers(states[i].state == DC_MUSIC_NO_PHONE ? DC_FEATURE_AWAY : DC_FEATURE_READY);
		s_music = (struct dc_phone_music){ .state = states[i].state };
		says();
		CHECK(lv_obj_is_hidden(part(s_page, "track")));
		publish_language("zh");
		turn(100);
		for (size_t j = 0; j < DC_ARRAY_SIZE(states); j++)
			CHECK_EQ(there(states[j].zh), i == j);
		publish_language("en");
		turn(100);
		for (size_t j = 0; j < DC_ARRAY_SIZE(states); j++)
			CHECK_EQ(there(states[j].en), i == j);
		CHECK_EQ(shown(), NONE);
	}
	/* It is there and has not told yet: nothing that would be taken back at once */
	s_music = (struct dc_phone_music){ .state = DC_MUSIC_NO_PHONE };
	says();
	for (size_t j = 0; j < DC_ARRAY_SIZE(states); j++)
		CHECK(!there(states[j].en));
	CHECK(lv_obj_is_hidden(part(s_page, "track")));
	track("Wind by the Sea", 0);
	says();
	CHECK(!lv_obj_is_hidden(part(s_page, "track")));
	CHECK(lv_obj_is_hidden(part(s_page, "none")));
	CHECK(there("Wind by the Sea") && there("Sam Lee"));
	/* A button for what the player cannot do is dim, and does nothing */
	CHECK_EQ(lv_obj_get_style_opa(part(s_page, "next"), LV_PART_MAIN), LV_OPA_COVER);
	s_music.can_next = 0;
	says();
	CHECK_EQ(lv_obj_get_style_opa(part(s_page, "next"), LV_PART_MAIN), 77);
	s_phone.n = 0;
	tap(s_page, "next");
	turn(20);
	CHECK_EQ(s_phone.n, 0);
	tap(s_page, "previous");
	turn(20);
	CHECK(s_phone.n == 1 && s_phone.ctl[0].action == DC_MUSIC_PREV);
	s_music.can_next = 1;
	says();
	tap(s_page, "next");
	turn(20);
	CHECK(s_phone.n == 2 && s_phone.ctl[1].action == DC_MUSIC_NEXT);
}

static void positions(void)
{
	unsigned int before;

	track("Wind by the Sea", 0);
	says();
	comes(NOTE, 500, __LINE__);
	reads("passed", "1:24", __LINE__);
	reads("left", "-2:36", __LINE__);
	CHECK_EQ(player("bar"), 350);
	turn(500);
	/* It goes on by itself, drawn once a second */
	before = s_published;
	s_frames = 0;
	frame_hook = count_frame;
	turn(3000);
	frame_hook = NULL;
	CHECK_EQ(s_published - before, 3);
	CHECK(s_frames >= 3 && s_frames <= 4);
	reads("passed", "1:27", __LINE__);
	reads("left", "-2:33", __LINE__);
	/* The phone's word comes a little late: no second back. A jump is one */
	s_music.position_ms = 86900;
	says();
	reads("passed", "1:27", __LINE__);
	s_music.position_ms = 20000;
	says();
	reads("passed", "0:20", __LINE__);
	/* Without an end there is no bar, and nothing is left */
	s_music.duration_ms = 0;
	says();
	reads("left", "", __LINE__);
	CHECK_EQ(player("bar"), 0);

	/* Paused it is not drawn and nothing waits */
	s_music.playing = 0;
	says();
	turn(1500);
	before = s_published;
	s_frames = 0;
	frame_hook = count_frame;
	turn(2500);
	frame_hook = NULL;
	CHECK_EQ(s_published, before);
	CHECK_EQ(s_frames, 0);
}

static void buttons(void)
{
	dc_call_t first;

	track("Wind by the Sea", 0);
	says();
	turn(100);
	CHECK(pauses());
	CHECK_EQ(player("size"), 100);
	/* The button changes before the phone has said anything, and the track stands */
	s_phone.n = 0;
	s_phone.silent = true;
	tap(s_page, "toggle");
	turn(20);
	CHECK(!pauses());
	CHECK_EQ(player("size"), 84);
	CHECK(s_phone.n == 1 && s_phone.ctl[0].action == DC_MUSIC_PAUSE);
	turn(1500);
	reads("passed", "1:24", __LINE__);
	/* What it still says of before does not change it back */
	s_music.position_ms = 85500;
	says();
	CHECK(!pauses());
	/* It refuses */
	dc_reply(s_phone.open, DC_EBUSY, NULL);
	turn(20);
	CHECK(pauses());
	reads("passed", "1:25", __LINE__);
	noticed("Phone didn't respond", __LINE__);

	/* It does it, and says so a while later */
	tap(s_page, "toggle");
	turn(20);
	dc_reply(s_phone.open, DC_OK, NULL);
	turn(SETTLE_MS / 2);
	CHECK(!pauses());
	s_music.playing = 0;
	s_music.position_ms = 87000;
	says();
	CHECK(!pauses());
	reads("passed", "1:27", __LINE__);
	turn(SETTLE_MS);
	CHECK(!pauses());
	/* On again, from there and at once */
	tap(s_page, "toggle");
	turn(20);
	CHECK(pauses());
	CHECK_EQ(s_phone.ctl[s_phone.n - 1].action, DC_MUSIC_PLAY);
	turn(1100);
	reads("passed", "1:28", __LINE__);
	/* It says it has done that, and it has not */
	dc_reply(s_phone.open, DC_OK, NULL);
	turn(SETTLE_MS / 2);
	CHECK(pauses());
	turn(SETTLE_MS / 2 + 100);
	CHECK(!pauses());
	reads("passed", "1:27", __LINE__);
	/* Twice before it answers: the last one counts, and the first one's end does not */
	tap(s_page, "toggle");
	turn(20);
	first = s_phone.open;
	tap(s_page, "toggle");
	turn(20);
	CHECK(!pauses());
	CHECK_EQ(s_phone.ctl[s_phone.n - 1].action, DC_MUSIC_PAUSE);
	dc_reply(first, DC_EBUSY, NULL);
	turn(20);
	CHECK(!pauses());
	dc_reply(s_phone.open, DC_OK, NULL);
	s_phone.silent = false;
	turn(20);
	CHECK(!pauses());
	noticed(NULL, __LINE__);
	/* The phone goes away under a button that has been pressed */
	s_phone.silent = true;
	tap(s_page, "toggle");
	turn(20);
	offers(DC_FEATURE_AWAY);
	s_music = (struct dc_phone_music){ .state = DC_MUSIC_NO_PHONE };
	says();
	CHECK(there("Your phone is not nearby"));
	offers(DC_FEATURE_READY);
	dc_reply(s_phone.open, DC_EBUSY, NULL);
	s_phone.silent = false;
	turn(20);
	track("Wind by the Sea", 0);
	says();
	CHECK(pauses());
	turn(500);
	noticed("Phone didn't respond", __LINE__);
}

static int32_t volume(void)
{
	return player("volume");
}

/* A turn of the crown by so many detents, as the layer that shows the page gives it on */
static void crown(int steps)
{
	const struct wm_input ev = { .kind = WM_INPUT_CROWN_TURN,
				     .steps = steps,
				     .phases = 4 * steps };

	CHECK(pm_page_turn(s_base, &ev));
}

static lv_opa_t bar_seen(void)
{
	return lv_obj_get_style_opa(part(s_page, "volume"), LV_PART_MAIN);
}

static void volumes(void)
{
	uint32_t from;

	track("Wind by the Sea", 0);
	says();
	turn(200);
	CHECK_EQ(bar_seen(), LV_OPA_TRANSP);
	CHECK_EQ(volume(), 60);
	/* The crown turns for a second: every step is seen, and the phone gets ten of them */
	s_phone.n = 0;
	from = osal_time_ms();
	while (osal_time_ms() - from < 600) {
		crown(-1);
		turn(60);
	}
	CHECK(volume() < 40);
	CHECK_EQ(bar_seen(), LV_OPA_COVER);
	/* What the phone says meanwhile is not shown */
	s_music.volume = 77;
	says();
	CHECK(volume() < 40);
	turn(GAP_MS + 60);
	CHECK(s_phone.n >= 3 && s_phone.n <= 9);
	for (unsigned int i = 0; i < s_phone.n; i++) {
		CHECK_EQ(s_phone.ctl[i].action, DC_MUSIC_VOLUME);
		CHECK(i == 0 || s_phone.at[i] - s_phone.at[i - 1] >= GAP_MS - 10);
	}
	CHECK_EQ(s_phone.ctl[s_phone.n - 1].value, volume());
	turn(REST_MS / 2);
	CHECK_EQ(bar_seen(), LV_OPA_COVER);
	CHECK(volume() < 40);
	/* Once it has rested the bar goes, and the volume is the phone's */
	turn(REST_MS + 500);
	CHECK_EQ(bar_seen(), LV_OPA_TRANSP);
	CHECK_EQ(volume(), 77);

	/* A player without a volume gets none, and there is no bar */
	s_phone.n = 0;
	s_music.can_volume = 0;
	says();
	(void)pm_page_turn(
		s_base, &(struct wm_input){ .kind = WM_INPUT_CROWN_TURN, .steps = 1, .phases = 4 });
	turn(200);
	CHECK_EQ(s_phone.n, 0);
	CHECK_EQ(player("turning"), 0);
	s_music.can_volume = 1;
	says();

	/* The dark cuts it off: the phone has the last one, and the next light has no bar */
	crown(1);
	turn(10);
	crown(1);
	turn(10);
	screen(DC_SCREEN_OFF);
	CHECK(s_phone.n >= 1);
	CHECK_EQ(s_phone.ctl[s_phone.n - 1].value, 87);
	screen(DC_SCREEN_ON);
	CHECK_EQ(player("turning"), 0);
	turn(500);
	CHECK_EQ(bar_seen(), LV_OPA_TRANSP);
	CHECK_EQ(s_phone.ctl[s_phone.n - 1].value, 87);
}

/* Only a page that is lit is followed, and only then does its position go on */
static void lights(void)
{
	unsigned int before, follows = s_phone.follows;

	track("Wind by the Sea", 0);
	says();
	CHECK_EQ(s_phone.follow, 1);
	screen(DC_SCREEN_OFF);
	CHECK(s_phone.follow == 0 && s_phone.follows == follows + 1);
	before = s_published;
	turn(2500);
	s_music.position_ms = 90000;
	says();
	CHECK_EQ(s_published, before);
	turn(1000);
	screen(DC_SCREEN_ON);
	CHECK(s_phone.follow == 1 && s_phone.follows == follows + 2);
	reads("passed", "1:31", __LINE__);
}

/* Another cover takes the place of one that is being read, which is then without its last pieces,
 * or whole and of a track that is over. It is never seen, and is no worse for it the next time */
static void replaced(bool whole)
{
	uint32_t from;

	track("None", 0);
	says();
	comes(NOTE, 2000, __LINE__);
	s_hold.last = whole;
	s_hold.id = 1;
	cover_comes(1);
	track("Whole", 1);
	says();
	CHECK_EQ(osal_sem_wait(s_hold.there, 2000), OSAL_OK);
	cover_comes(3);
	track("Next", 3);
	says();
	CHECK_EQ(shown(), NOTE);
	osal_sem_post(s_hold.go);
	from = osal_time_ms();
	while (shown() == NOTE && osal_time_ms() - from < 2000)
		turn(5);
	CHECK_EQ(shown(), GRAY);
	turn(300);
	CHECK_EQ(shown(), GRAY);
	cover_comes(1);
	track("Whole", 1);
	says();
	comes(COVER, 2000, __LINE__);
}

static void covers(void)
{
	/* One that is there, with the page's ground made from it */
	cover_comes(1);
	track("Wind by the Sea", 1);
	says();
	comes(COVER, 2000, __LINE__);
	if (picture() && ground()) {
		const lv_draw_buf_t *p = picture();
		const uint8_t *alpha = p->data + p->header.stride * p->header.h;

		CHECK(p->header.w == 168 && p->header.h == 168);
		CHECK(alpha[0] == 0 && alpha[167] == 0 && alpha[84] == 255 &&
		      alpha[84 * 168] == 255);
		CHECK(ground()->header.w == PANEL_W && ground()->header.h == PANEL_H);
	}
	/* The next track's is late: the last one stays, then there is a note, then it comes */
	track("Next", 3);
	says();
	turn(WAIT_MS - 500);
	CHECK_EQ(shown(), COVER);
	comes(NOTE, 1500, __LINE__);
	cover_comes(3);
	comes(GRAY, 2000, __LINE__);
	/* The same number again is nothing new */
	cover_comes(3);
	says();
	turn(100);
	CHECK_EQ(shown(), GRAY);
	/* One that is no picture, and a track without one */
	cover_comes(2);
	track("Broken", 2);
	says();
	comes(NOTE, 2000, __LINE__);
	turn(300);
	CHECK_EQ(shown(), NOTE);
	cover_comes(1);
	track("Whole", 1);
	says();
	comes(COVER, 2000, __LINE__);
	track("None", 0);
	says();
	comes(NOTE, 2000, __LINE__);
	replaced(false);
	replaced(true);
	/* In the dark the time of one that does not come stands still */
	track("Dark", 3);
	says();
	screen(DC_SCREEN_OFF);
	turn(WAIT_MS + 500);
	CHECK_EQ(shown(), COVER);
	screen(DC_SCREEN_ON);
	turn(WAIT_MS - 1000);
	CHECK_EQ(shown(), COVER);
	comes(NOTE, 2000, __LINE__);
	/* No track, no picture */
	s_music = (struct dc_phone_music){ .state = DC_MUSIC_NOTHING };
	says();
	turn(300);
	CHECK_EQ(shown(), NONE);
}

/* The surface is entered with its page there, and left however far it is */
static bool enter(void)
{
	s_base = pm_page_build(&music_desc, "root");
	CHECK(s_base != NULL);
	if (s_base == NULL)
		return false;
	pm_page_show(s_base);
	CHECK_EQ(music_desc.system->enter(), 0);
	s_page = pm_page_host(s_base);
	turn(50);
	return true;
}

static void leave(void)
{
	music_desc.system->leave();
	pm_unwind();
	pm_page_drop(s_base);
	s_base = NULL;
	s_page = NULL;
	turn(500);
}

/* Each way to go leaves nothing behind: a cover on its way, a button and a volume without an
 * answer, the dark */
static void leaves(void)
{
	struct osal_heap_stats before, after;
	lv_mem_monitor_t had, has;
	unsigned int follows;

	for (int round = 0; round < 3; round++) {
		osal_heap_stats(&before);
		lv_mem_monitor(&had);
		cover_comes(1);
		track("Wind by the Sea", 1);
		says();
		if (!enter())
			return;
		/* Entered with what the phone said before */
		reads("passed", "1:24", __LINE__);
		s_phone.silent = true;
		tap(s_page, "toggle");
		s_phone.n = 0;
		crown(2);
		for (int i = 0; i < 100 && player("volume") != 70; i++)
			turn(5);
		CHECK_EQ(player("volume"), 70);
		if (round == 1)
			comes(COVER, 2000, __LINE__);
		if (round == 2)
			screen(DC_SCREEN_OFF);
		follows = s_phone.follows;
		leave();
		CHECK_EQ(s_phone.follow, 0);
		CHECK_EQ(s_phone.follows, follows + (round != 2));
		/* The volume the bar had got to, though the one before it had only just gone, and
		 * none from before the page was there */
		for (unsigned int i = 0; i < s_phone.n; i++)
			CHECK(s_phone.ctl[i].action != DC_MUSIC_VOLUME ||
			      s_phone.ctl[i].value >= 60);
		CHECK_EQ(s_phone.ctl[s_phone.n - 1].action, DC_MUSIC_VOLUME);
		CHECK_EQ(s_phone.ctl[s_phone.n - 1].value, 70);
		/* An answer that nobody waits for any more */
		s_phone.silent = false;
		dc_reply(s_phone.open, DC_OK, NULL);
		if (round == 2)
			screen(DC_SCREEN_ON);
		/* Nobody is there for the phone's word */
		s_published = 0;
		says();
		turn(1500);
		CHECK_EQ(s_published, 0);
		osal_heap_stats(&after);
		lv_mem_monitor(&has);
		if (round > 0) {
			CHECK_EQ(after.used, before.used);
			CHECK_EQ(has.used_cnt, had.used_cnt);
		}
	}
}

/* ---------------------------------------------------------------- what the panel has */

/* The px of the bar that are filled, along its middle */
static int32_t bar_px(void)
{
	lv_area_t at;
	int32_t n = 0;

	lv_obj_get_coords(part(s_page, "crown"), &at);
	for (int32_t y = at.y1; y <= at.y2; y++)
		n += panel_at((at.x1 + at.x2) / 2, y) == 0xffff;
	return n;
}

static void watched(uint32_t ms, unsigned int line)
{
	uint32_t from = osal_time_ms();

	do {
		run_for(5);
		dc_exec_run(s_ex);
		panel_look(__FILE__, line);
	} while (osal_time_ms() - from < ms);
}

/* The crown by contacts, four to a detent, as the driver tells of them */
static void contacts(int phases, uint32_t ms, unsigned int line)
{
	const struct wm_input ev = { .kind = WM_INPUT_CROWN_TURN,
				     .steps = phases / 4,
				     .phases = phases };

	CHECK(pm_page_turn(s_base, &ev));
	watched(ms, line);
}

/* Slowly to an end: the last px of the way is gone as soon as the others, and is not left there
 * alone until the motion has come to rest */
static void arrives(int way, unsigned int line)
{
	const int32_t all = lv_obj_get_height(part(s_page, "crown")), end = way > 0 ? all : 0;
	uint32_t from, since = 0, longest = 0;

	for (int i = 0; i < 3; i++)
		contacts(4 * way, 320, line);
	contacts(4 * way, 5, line);
	from = osal_time_ms();
	while (osal_time_ms() - from < 600) {
		watched(5, line);
		if (LV_ABS(bar_px() - end) != 1)
			since = 0;
		else if (since == 0)
			since = osal_time_ms();
		else
			longest = LV_MAX(longest, osal_time_ms() - since);
	}
	CHECK_EQ(bar_px(), end);
	printf("  the last px %s for %u ms\n", way > 0 ? "to come" : "to go", longest);
	CHECK(longest < 80);
}

/* The volume under the crown, and the page that runs meanwhile, on a panel of this size */
static void drawn(int32_t w, int32_t h, int32_t align)
{
	lv_display_set_resolution(lv_display_get_default(), w, h);
	cover_comes(1);
	track("Wind by the Sea", 1);
	says();
	if (!enter())
		return;
	comes(COVER, 2000, __LINE__);
	turn(300);
	if (panel_start(align)) {
		/* One contact after another, slowly and fast, each way and to both ends */
		for (int i = 0; i < 12; i++)
			contacts(1, 40, __LINE__);
		for (int i = 0; i < 30; i++)
			contacts(-1, 15, __LINE__);
		for (int i = 0; i < 12; i++)
			contacts(8, 20, __LINE__);
		for (int i = 0; i < 14; i++)
			contacts(-12, 20, __LINE__);
		contacts(16, 400, __LINE__);
		arrives(-1, __LINE__);
		contacts(64, 400, __LINE__);
		arrives(1, __LINE__);
		for (int i = 0; i < 24; i++)
			contacts(i % 3 ? 2 : -2, 30, __LINE__);
		/* It rests until the bar has gone, and turns the other way while it goes */
		watched(REST_MS + 500, __LINE__);
		contacts(4, REST_MS + 100, __LINE__);
		for (int i = 0; i < 8; i++)
			contacts(-4, 30, __LINE__);
		watched(REST_MS + 150, __LINE__);
		contacts(24, 60, __LINE__);
		watched(REST_MS + 600, __LINE__);
		panel_stop("the volume", 100);
	}
	leave();
}

/* A launch from the launcher, whose pictures are of the page long before the player is entered: it
 * has the track where it is now, and not where the visit before left it. Nobody looks yet, and a
 * launch that is given up leaves nothing behind */
static void launched(void)
{
	unsigned int follows;
	nav_token_t token;
	int rc = 0;

	/* Navigation asks what the phone can do. test_need.c starts it anew */
	need_start();
	offers(DC_FEATURE_READY);
	track("Wind by the Sea", 0);
	says();
	if (!enter())
		return;
	leave();
	CHECK_EQ(player("playing"), 1);
	s_music.position_ms = 20000;
	s_music.playing = 0;
	s_music.volume = 35;
	says();
	follows = s_phone.follows;
	token = nav_predict(music_desc.name);
	CHECK(token != 0);
	for (int i = 0; token && rc == 0 && i < 400; i++) {
		turn(5);
		rc = nav_continue(token);
	}
	CHECK_EQ(rc, 1);
	s_page = nav_host(token);
	if (s_page != NULL) {
		reads("passed", "0:20", __LINE__);
		reads("left", "-3:40", __LINE__);
		CHECK(!pauses());
		CHECK_EQ(player("size"), 84);
		CHECK_EQ(player("volume"), 35);
	}
	s_page = NULL;
	nav_cancel(token);
	s_published = 0;
	turn(1500);
	CHECK_EQ(s_published, 0);
	CHECK_EQ(s_phone.follows, follows);
}

void test_music(void)
{
	dc_sub_t sub;

	publish_language("en");
	test_plays_forget();
	s_ex = dc_exec_create(kick, NULL);
	CHECK(s_ex != NULL);
	if (s_ex == NULL)
		return;
	CHECK_EQ(dc_command_handle(&dc_phone_music_ctl, s_ex, on_ctl, NULL), DC_OK);
	CHECK_EQ(dc_command_handle(&dc_phone_music_follow, s_ex, on_follow, NULL), DC_OK);
	CHECK_EQ(dc_query_provide(&dc_phone_cover_read, cover_read, NULL), DC_OK);
	s_hold.there = osal_sem_create(0, 1);
	s_hold.go = osal_sem_create(0, 1);
	CHECK(s_hold.there != NULL && s_hold.go != NULL);
	if (s_hold.there == NULL || s_hold.go == NULL)
		return;
	screen(DC_SCREEN_ON);
	s_music = (struct dc_phone_music){ .state = DC_MUSIC_NO_PHONE };
	says();
	if (!enter())
		return;
	sub = dc_subscribe(music_desc.topics[0], s_ex, on_player, NULL);
	CHECK(sub != NULL);
	CHECK_EQ(s_phone.follow, 1);
	texts();
	positions();
	buttons();
	volumes();
	lights();
	covers();
	leave();
	leaves();
	drawn(PANEL_W, PANEL_H, 2);
	drawn(412, 496, 4);
	lv_display_set_resolution(lv_display_get_default(), PANEL_W, PANEL_H);
	launched();
	dc_unsubscribe(sub);
}
