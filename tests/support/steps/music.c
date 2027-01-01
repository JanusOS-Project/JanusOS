// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The watch test of Now Playing (docs/architecture/now-playing.md) without a phone, for the
 * development RAM image of the HK10 Pro Max+ only (-DJANUS_TEST_RAM_STEPS=music), as steps of the
 * watch step runner (watch_steps.h). The table is the companion: it says what the phone can do and
 * what it plays, does what it is asked for, and has covers of 200 by 200 px, drawn by code, whose
 * bytes it gives. So its image has no companion of its own.
 *
 * The sign on the face, the page by a tap on it and the two ways back, a title that runs, the
 * control center over that, the volume by the crown, a pause, the next track with another cover,
 * and the page from the launcher. The line of a window that brings a cover has how long that took,
 * from the moment the watch has its bytes to the frame it is in, and how much of the heap is free
 * then. With CONFIG_JANUS_GUI_PROFILE the page is held against its budget
 * (docs/architecture/performance.md), and the lines of "title runs" have the pace of its frames,
 * of which a title at 40 px a second asks for no more than 40.
 */
#include "../watch_steps.h"

#include "../../../main/sim/fake_cover.h"
#include "apps/apps.h"
#include "datacenter/datacenter.h"
#include "datacenter/fields.h"
#include "datacenter/topics/phone.h"
#include "gui/gui.h"
#include "lvgl.h"
#include "osal/mem.h"
#include "osal/time.h"
#include "wm/layer.h"

#include <errno.h>
#include <string.h>
#include <zephyr/sys/printk.h>
#include <zephyr/sys/util.h>

#ifdef CONFIG_JANUS_COMPANION
#error "This watch test is the phone itself: build it without CONFIG_JANUS_COMPANION"
#endif

/* The budgets, in ms */
#define FIRST 200
#define AGAIN 100
/* The volume there is, and what a detent of the crown changes it by
 * (assets/system/music/root.xml) */
#define VOLUME	    60
#define VOLUME_STEP 5
/* How long a title is watched that begins to run after 2 s */
#define RUNS_MS 6000

/* ---------------------------------------------------------------- the phone */

/* The last is Chinese where the image has the font for it (watch_steps.cmake): the page is checked
 * for missing glyphs, and an image without that font has more memory, not a wrong page */
static const struct track {
	uint32_t duration_ms;
	const char *title, *artist, *line;
} s_tracks[] = {
	{ 201000, "The Long Way Round the Harbour, Slowly, in the Rain", "Paper Boats", "" },
	{ 238000, "Wind by the Sea", "Sam Lee", "And the tide knows the way back home" },
#ifdef JANUS_TEST_WITHOUT_HAN
	{ 95000, "Low Tide", "The Ferrymen", "" },
#else
	{ 95000, "今天的步数", "手机", "" },
#endif
};

static struct dc_phone_music s_music;
static size_t s_track;
/* The cover of a track, whose number is its place from 1 on. Read on another thread, and never
 * changed once the phone has come */
static struct {
	uint8_t *bytes;
	size_t size;
} s_covers[ARRAY_SIZE(s_tracks)];
/* What it was asked for last */
static struct dc_phone_music_ctl s_asked;

/* The cover on its way: when the watch had its bytes, when its pictures were made and when the
 * first frame with them was, by osal_time_ms(); the last two 0 until then */
static struct {
	uint32_t given, made, seen;
	size_t free;
} s_cover;

static int cover_read(const void *key, void *buf, size_t size, size_t *len, void *user)
{
	const struct dc_phone_cover_at *at = key;

	ARG_UNUSED(user);
	if (!at->id || at->id > ARRAY_SIZE(s_covers)) {
		return DC_ENODATA;
	}
	if (at->offset > s_covers[at->id - 1].size) {
		return DC_EINVAL;
	}
	*len = MIN(size, s_covers[at->id - 1].size - at->offset);
	memcpy(buf, s_covers[at->id - 1].bytes + at->offset, *len);
	return DC_OK;
}

static int say(void)
{
	return dc_publish(&dc_phone_music, &s_music, sizeof(s_music));
}

/* The bytes of the track's cover have come, as they do after the track */
static int give_cover(void)
{
	const struct dc_phone_cover cover = { .id = s_music.cover,
					      .size = (uint32_t)s_covers[s_track].size };

	memset(&s_cover, 0, sizeof(s_cover));
	s_cover.given = osal_time_ms();
	return dc_publish(&dc_phone_cover, &cover, sizeof(cover));
}

static void move_to(uint32_t position_ms)
{
	s_music.position_ms = position_ms;
	s_music.at_ms = osal_time_ms();
}

/* Where the track is now */
static uint32_t position(void)
{
	return s_music.position_ms + (s_music.playing ? osal_time_ms() - s_music.at_ms : 0);
}

static void set_track(size_t track, uint32_t position_ms)
{
	const struct track *t = &s_tracks[track];

	s_track = track;
	s_music.duration_ms = t->duration_ms;
	s_music.cover = (uint32_t)track + 1;
	snprintk(s_music.title, sizeof(s_music.title), "%s", t->title);
	snprintk(s_music.artist, sizeof(s_music.artist), "%s", t->artist);
	snprintk(s_music.line, sizeof(s_music.line), "%s", t->line);
	move_to(position_ms);
}

static void on_ctl(dc_call_t call, const void *args, void *user)
{
	bool another = false;

	ARG_UNUSED(user);
	s_asked = *(const struct dc_phone_music_ctl *)args;
	switch (s_asked.action) {
	case DC_MUSIC_PLAY:
	case DC_MUSIC_PAUSE:
		move_to(position());
		s_music.playing = s_asked.action == DC_MUSIC_PLAY;
		break;
	case DC_MUSIC_VOLUME:
		s_music.volume = s_asked.value;
		break;
	default:
		set_track((s_track + 1) % ARRAY_SIZE(s_tracks), 0);
		another = true;
		break;
	}
	(void)say();
	dc_reply(call, DC_OK, NULL);
	if (another) {
		(void)give_cover();
	}
}

/* Somebody looks: from here on the phone sends the cover */
static void on_follow(dc_call_t call, const void *args, void *user)
{
	const struct dc_phone_music_follow *follow = args;

	ARG_UNUSED(user);
	dc_reply(call, DC_OK, NULL);
	if (follow->on) {
		(void)give_cover();
	}
}

/* The end of a job of Now Playing's (wm/music/cover.c): its pictures are the page's by the next
 * frame */
static void on_made(const struct dc_topic *topic, const void *data, void *user)
{
	const struct dc_field *status = dc_field_find(topic, "status");
	int64_t value;

	ARG_UNUSED(user);
	if (s_cover.given && !s_cover.made && status &&
	    dc_field_get_int(status, data, &value) == DC_OK && value == DC_OK) {
		s_cover.made = osal_time_ms();
	}
}

static void on_frame(lv_event_t *e)
{
	struct osal_heap_stats heap;

	ARG_UNUSED(e);
	if (s_cover.made && !s_cover.seen) {
		s_cover.seen = osal_time_ms();
		if (!osal_heap_stats(&heap)) {
			s_cover.free = heap.size - heap.used;
		}
	}
}

/* It is paired and near, and plays. As ws_step::action */
static int phone_comes(void)
{
	const struct dc_phone_features can = { .media = DC_FEATURE_READY };
	const struct apps_desc *music = apps_lookup("music");
	dc_exec_t gui = gui_dc_exec();

	if (!music || music->ntopics < 2) {
		return -ENOENT;
	}
	for (size_t i = 0; i < ARRAY_SIZE(s_covers); i++) {
		s_covers[i].bytes = osal_malloc(FAKE_COVER_MAX);
		if (!s_covers[i].bytes) {
			return -ENOMEM;
		}
		s_covers[i].size =
			fake_cover_draw((unsigned int)i, s_covers[i].bytes, FAKE_COVER_MAX);
		if (!s_covers[i].size) {
			return -ENOSPC;
		}
	}
	if (dc_query_provide(&dc_phone_cover_read, cover_read, NULL) != DC_OK ||
	    dc_command_handle(&dc_phone_music_ctl, gui, on_ctl, NULL) != DC_OK ||
	    dc_command_handle(&dc_phone_music_follow, gui, on_follow, NULL) != DC_OK ||
	    !dc_subscribe(music->topics[1], gui, on_made, NULL)) {
		return -EBUSY;
	}
	lv_display_add_event_cb(lv_display_get_default(), on_frame, LV_EVENT_RENDER_READY, NULL);
	s_music = (struct dc_phone_music){ .state = DC_MUSIC_TRACK,
					   .playing = 1,
					   .can_next = 1,
					   .can_prev = 1,
					   .can_volume = 1,
					   .volume = VOLUME,
					   .rate_percent = 100 };
	set_track(0, 84000);
	return dc_publish(&dc_phone_features, &can, sizeof(can)) == DC_OK && say() == DC_OK ? 0 :
											      -EIO;
}

/* Somebody pauses at the phone, and goes on there */
static int paused_there(void)
{
	move_to(position());
	s_music.playing = 0;
	return say() == DC_OK ? 0 : -EIO;
}

static int phone_goes(void)
{
	const struct dc_phone_features none = { .media = DC_FEATURE_AWAY };

	s_music = (struct dc_phone_music){ .state = DC_MUSIC_NO_PHONE };
	return dc_publish(&dc_phone_features, &none, sizeof(none)) == DC_OK && say() == DC_OK ?
		       0 :
		       -EIO;
}

/* ---------------------------------------------------------------- what is on the screen */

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

/* The object with an XML id that can be seen, NULL without */
static lv_obj_t *on_screen(const char *id)
{
	struct search s = { .id = id };

	lv_obj_tree_walk(lv_screen_active(), find_seen, &s);
	return s.found;
}

/* The sign over the face that something plays (assets/system/signs.xml) */
static bool sign_there(void)
{
	return on_screen("music") != NULL;
}

static bool sign_gone(void)
{
	return !sign_there();
}

static bool the_sign(int *x, int *y)
{
	lv_obj_t *sign = on_screen("music");
	lv_area_t a;

	if (!sign) {
		return false;
	}
	lv_obj_get_coords(sign, &a);
	*x = (a.x1 + a.x2) / 2;
	*y = (a.y1 + a.y2) / 2;
	return true;
}

static bool music_icon(int *x, int *y)
{
	return ws_launcher_icon("music", x, y);
}

static bool face_icon(int *x, int *y)
{
	return ws_launcher_icon(NULL, x, y);
}

/* The control center is up, or it and its layer are gone */
static bool center_up(void)
{
	return !strcmp(layer_top()->name, "control") && lv_screen_active() != layer_screen();
}

static bool center_gone(void)
{
	return strcmp(layer_top()->name, "control") && lv_screen_active() == layer_screen();
}

/* A field of music/player, what the page shows beside the phone's word; -1 without */
static int player(const char *name)
{
	const struct apps_desc *music = apps_lookup("music");
	const struct dc_topic *t = music ? music->topics[0] : NULL;
	const struct dc_field *f = t ? dc_field_find(t, name) : NULL;
	uint32_t data[32];
	int64_t value;

	if (!f || t->size > sizeof(data) || dc_read(t, data, t->size) != DC_OK ||
	    dc_field_get_int(f, data, &value) != DC_OK) {
		return -1;
	}
	return (int)value;
}

/* A running line's belt, which holds its text twice (gui/widgets/marquee.c) */
static lv_obj_t *belt(const char *id)
{
	lv_obj_t *line = on_screen(id);

	return line ? lv_obj_get_child(line, 0) : NULL;
}

/* The page has the track's title, and the second it is at: the one of a moment ago may stand */
static bool on_page(void)
{
	lv_obj_t *title = belt("title"), *passed = on_screen("passed");
	uint32_t second = position() / 1000;
	char now[16], before[16];

	if (!title || !passed ||
	    strcmp(lv_label_get_text(lv_obj_get_child(title, 0)), s_music.title)) {
		return false;
	}
	snprintk(now, sizeof(now), "%u:%02u", second / 60, second % 60);
	second -= second > 0;
	snprintk(before, sizeof(before), "%u:%02u", second / 60, second % 60);
	return !strcmp(lv_label_get_text(passed), now) ||
	       !strcmp(lv_label_get_text(passed), before);
}

static bool cover_seen(void)
{
	return s_cover.seen != 0;
}

/* The page with its cover and the ground made of it */
static bool with_cover(char *note, size_t size)
{
	lv_obj_t *cover = on_screen("cover"), *ground = on_screen("ground");
	const char *lacks = !on_page()				 ? "the title or time" :
			    !cover || !lv_image_get_src(cover)	 ? "the cover" :
			    !ground || !lv_image_get_src(ground) ? "the ground" :
			    ws_missing()			 ? "glyphs" :
								   NULL;

	/* What fails goes first: there is no room for all of it */
	snprintk(note, size, "%s%s%scover made in %u ms, seen in %u, %u KB free",
		 lacks ? "without " : "", lacks ? lacks : "", lacks ? ", " : "",
		 s_cover.made - s_cover.given, s_cover.seen - s_cover.given,
		 (unsigned int)(s_cover.free / 1024));
	return !lacks;
}

/* The title has begun to run, and has gone on for a while */
static bool has_run(void)
{
	static uint32_t from;
	lv_obj_t *title = belt("title");

	if (!title || !lv_obj_get_style_x(title, LV_PART_MAIN)) {
		from = osal_time_ms();
		return false;
	}
	return from && osal_time_ms() - from >= RUNS_MS;
}

static bool runs(char *note, size_t size)
{
	lv_obj_t *title = belt("title");

	snprintk(note, size, "%d px along",
		 title ? (int)-lv_obj_get_style_x(title, LV_PART_MAIN) : 0);
	return on_page();
}

static bool louder(void)
{
	return s_music.volume == VOLUME + 2 * VOLUME_STEP && !player("turning");
}

static bool is_louder(char *note, size_t size)
{
	snprintk(note, size, "the phone has %u, the page %d", s_music.volume, player("volume"));
	return s_asked.action == DC_MUSIC_VOLUME && player("volume") == s_music.volume;
}

/* The button shows what a tap does next, and the cover of a track that stands is smaller */
static bool stands(char *note, size_t size)
{
	snprintk(note, size, "playing %d, cover at %d %%", player("playing"), player("size"));
	return !s_music.playing && !player("playing") && player("size") < 100 && on_page();
}

static bool plays(char *note, size_t size)
{
	snprintk(note, size, "playing %d, cover at %d %%", player("playing"), player("size"));
	return s_music.playing && player("playing") == 1 && player("size") == 100 && on_page();
}

/* ---------------------------------------------------------------- the rows */

/* The face */
#define FACE(what_, event_, until_, ...) \
	{ .what = (what_),               \
	  .event = (event_),             \
	  .layer = "root",               \
	  .front = ws_none,              \
	  .until = (until_),             \
	  __VA_ARGS__ }

/* The page over it, or over the launcher. The crown's target is the bar of the volume */
#define PAGE(what_, event_, layer_, volume_, check_, ...) \
	{ .what = (what_),                                \
	  .event = (event_),                              \
	  .layer = (layer_),                              \
	  .front = "music",                               \
	  .target = "crown",                              \
	  .value = (volume_),                             \
	  .check = (check_),                              \
	  __VA_ARGS__ }

/* A press of the crown that leaves the launcher on top */
#define TO_LAUNCHER(what_, taker_) \
	{ .what = (what_),         \
	  .event = WS_PRESS,       \
	  .taker = (taker_),       \
	  .layer = "launcher",     \
	  .front = ws_none }

#define LOUD (VOLUME + 2 * VOLUME_STEP)

static const struct ws_step s_steps[] = {
	/* 1 to 3: the sign, the page by it, and its title, longer than there is room for */
	FACE("1 the phone plays", WS_ACTION, sign_there, .action = phone_comes),
	PAGE("2 tap the sign", WS_TAP, "visited", VOLUME, with_cover, .at = the_sign,
	     .until = cover_seen, .settle_ms = 5000, .respond_ms = FIRST),
	PAGE("3 title runs", WS_NOTHING, "visited", VOLUME, runs, .until = has_run,
	     .settle_ms = 12000),
	/* 4 and 5: the center over what moves */
	{ .what = "4 side key",
	  .event = WS_SIDE_PRESS,
	  .layer = "control",
	  .front = "music",
	  .target = "list",
	  .until = center_up,
	  .respond_ms = AGAIN },
	PAGE("5 side key again", WS_SIDE_PRESS, "visited", VOLUME, plays, .taker = "control",
	     .until = center_gone, .respond_ms = AGAIN),
	/* 6 to 10: what the page asks the phone for */
	PAGE("6 crown +2", WS_TURN, "visited", LOUD, is_louder, .contacts = WS_DETENTS(2),
	     .taker = "visited", .pulse = "detent", .several = true, .until = louder),
	PAGE("7 tap pause", WS_TAP, "visited", LOUD, stands, .id = "toggle"),
	PAGE("8 tap play", WS_TAP, "visited", LOUD, plays, .id = "toggle"),
	PAGE("9 tap next", WS_TAP, "visited", LOUD, with_cover, .id = "next", .until = cover_seen,
	     .settle_ms = 5000),
	PAGE("10 tap next", WS_TAP, "visited", LOUD, with_cover, .id = "next", .until = cover_seen,
	     .settle_ms = 5000),
	/* 11 to 13: back to the face by the crown, and by a finger from the edge */
	FACE("11 crown press", WS_PRESS, sign_there, .taker = "visited", .respond_ms = AGAIN),
	PAGE("12 tap the sign", WS_TAP, "visited", LOUD, with_cover, .at = the_sign,
	     .until = cover_seen, .settle_ms = 5000, .respond_ms = AGAIN),
	FACE("13 edge swipe", WS_EDGE_SWIPE, sign_there),
	/* 14 to 18: paused at the phone there is no sign, and the page is the launcher's */
	FACE("14 paused at the phone", WS_ACTION, sign_gone, .action = paused_there),
	TO_LAUNCHER("15 face press", "root"),
	PAGE("16 tap now playing", WS_TAP, "launched", LOUD, stands, .at = music_icon,
	     .until = cover_seen, .settle_ms = 5000, .respond_ms = AGAIN),
	TO_LAUNCHER("17 now playing press", "launched"),
	FACE("18 tap face", WS_TAP, NULL, .at = face_icon),
	FACE("19 the phone goes", WS_ACTION, sign_gone, .action = phone_goes),
};

const struct ws_test ws_table = {
	.name = "music test",
	.steps = s_steps,
	.nsteps = ARRAY_SIZE(s_steps),
};
