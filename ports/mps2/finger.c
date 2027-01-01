// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * A finger that goes by the board's clock, whatever the GUI thread is doing: the points of a script
 * come one a turn of its loop, so such a finger waits for a page that is late. This one makes a
 * point every 5 ms from a timer, as the watch's panel driver does. Each frame is looked at for how
 * far a slide has the page in front moved, and at the end one line says:
 *
 *   finger: drag moved_ms=T page_px=P finger_px=F frames=N gap_ms=G lag_px=L glide_ms=A over_ms=O
 *           the first frame with the page off its place came T ms after the touch, the page P px
 *           and the finger F px from where they were; of the N frames up to the lift the longest
 *           was G ms after the one before, and the page at most L px behind the finger; the next
 *           frame came A ms after the lift, and the last of the slide O ms after it
 *   finger: tap moved_ms=T page_px=P frames=N gap_ms=G over_ms=O
 *           the same from the lift on
 *   finger: none first_ms=T frames=N gap_ms=G
 *           without a finger, for a motion a key asks for: N frames were drawn in the time asked
 *           for, whoever moved, the first of them T ms after its beginning
 *   finger: swipe moved_ms=T finger_px=F behind_px=B frames=N gap_ms=G most_px=M mean_px=A on_ms=O
 *           last_px=L
 *           a finger as one on a wrist is, that draws a sheet up (tr_sheet()): the first frame with
 *           the sheet in sight came T ms after the touch, the finger F px from where it was and B
 *           px before the sheet's edge; in the N frames from there to the lift, the longest G ms
 *           after the one before, the two were M px apart at most and A on average; from O ms after
 *           the touch on they were never farther apart than the finger goes in two frames; in the
 *           last one the finger was L px before the edge
 *
 * A number that did not come up is -1: the page never moved.
 */
#include "finger.h"

#include "sim_cmd.h"

#include "gui/transition.h"
#include "osal/osal.h"

#include <zephyr/kernel.h>

#include <stdio.h>
#include <string.h>

#define EVERY_MS 5
/* Two frames of the panel, which a page is behind the finger at most */
#define BEHIND_MS 35
/* A slide that is not seen to end within this is not looked at any longer */
#define OVER_MS 1000

static struct {
	struct k_timer timer;
	int x0, y0, x1, y1;
	/* px/s of a drag, whose way is all px long; how long a tap lasts, in ms */
	int speed, all, contact;
	/* The time from a point to the next, in ms; of how many one is lost, 0 for none; how far to
	 * the side the way bends, in px; and how long the finger rests at its end, in ms */
	int every, lose, bend, rest;
	unsigned int points;
	bool tap, sheet, busy;
	/* When it went down, and up, 0 before */
	uint32_t down;
	atomic_t lift;
} s_way;

static struct {
	int moved, page, finger, frames, gap, lag, glide, over;
	/* A sheet's distance from the finger: at first, at most, in all and last; and since when it
	 * has been on it */
	int behind, most, sum, last_px, on;
	/* When the frame before was, 0 for none */
	uint32_t last;
} s_seen;

/* The frames of the ms from then on, no ms for none to look at */
static struct {
	uint32_t from, ms, last;
	int first, frames, gap;
} s_look;

/* How far a drag has got by its last point, ms after the touch */
static int gone(uint32_t ms)
{
	int64_t px = (int64_t)s_way.speed * (ms / s_way.every * s_way.every) / 1000;

	return (int)MIN(px, s_way.all);
}

/* Where that is */
static lv_point_t place(int px)
{
	lv_point_t at = { s_way.x0, s_way.y0 };

	if (s_way.all) {
		at.x += (s_way.x1 - s_way.x0) * px / s_way.all;
		at.y += (s_way.y1 - s_way.y0) * px / s_way.all;
		/* A parabola over the way, that far beside it in the middle */
		at.x += (int64_t)4 * s_way.bend * px * (s_way.all - px) / s_way.all / s_way.all;
	}
	return at;
}

static void point(struct k_timer *timer)
{
	uint32_t now = osal_time_ms(), ms = now - s_way.down;
	int px = s_way.tap ? 0 : gone(ms);
	bool over = s_way.tap ? ms >= (uint32_t)s_way.contact :
				px == s_way.all && ms >= (uint32_t)s_way.all * 1000 / s_way.speed +
								   (uint32_t)s_way.rest;
	lv_point_t at = place(px);

	s_way.points++;
	if (over || !s_way.lose || s_way.points % s_way.lose)
		screen_finger(at.x, at.y, !over);
	if (!over)
		return;
	atomic_set(&s_way.lift, (atomic_val_t)now);
	k_timer_stop(timer);
}

bool finger_cmd(const char *args)
{
	unsigned int ms;
	int dx, dy;

	if (s_way.busy || s_look.ms)
		return false;
	if (sscanf(args, "none %u", &ms) == 1) {
		s_look.from = osal_time_ms();
		s_look.first = -1;
		s_look.frames = s_look.gap = 0;
		s_look.ms = ms;
		return ms > 0;
	}
	s_way.every = EVERY_MS;
	s_way.lose = s_way.bend = s_way.rest = 0;
	s_way.tap = sscanf(args, "tap %d %d %d", &s_way.x0, &s_way.y0, &s_way.contact) == 3;
	s_way.sheet = sscanf(args, "swipe %d %d %d %d %d %d %d %d %d", &s_way.x0, &s_way.y0,
			     &s_way.x1, &s_way.y1, &s_way.speed, &s_way.every, &s_way.lose,
			     &s_way.bend, &s_way.rest) == 9;
	if (s_way.tap) {
		s_way.x1 = s_way.x0;
		s_way.y1 = s_way.y0;
	} else if (s_way.sheet) {
		if (s_way.speed <= 0 || s_way.every <= 0 || s_way.lose < 0 || s_way.rest < 0)
			return false;
	} else if (sscanf(args, "drag %d %d %d %d %d", &s_way.x0, &s_way.y0, &s_way.x1, &s_way.y1,
			  &s_way.speed) != 5 ||
		   s_way.speed <= 0) {
		return false;
	}
	dx = s_way.x1 - s_way.x0;
	dy = s_way.y1 - s_way.y0;
	s_way.all = MAX(LV_ABS(dx), LV_ABS(dy));
	if (!s_way.tap && !s_way.all)
		return false;
	s_seen.moved = s_seen.page = s_seen.finger = s_seen.glide = s_seen.over = -1;
	s_seen.behind = s_seen.on = -1;
	s_seen.frames = s_seen.gap = s_seen.lag = s_seen.most = s_seen.sum = s_seen.last_px = 0;
	s_seen.last = 0;
	atomic_clear(&s_way.lift);
	s_way.busy = true;
	s_way.points = 0;
	s_way.down = osal_time_ms();
	screen_finger(s_way.x0, s_way.y0, true);
	k_timer_init(&s_way.timer, point, NULL);
	k_timer_start(&s_way.timer, K_MSEC(s_way.every), K_MSEC(s_way.every));
	return true;
}

/* The pictures of whole pages that a slide moves, how far the one that is, or was, in its place is
 * from there on the finger's way; -1 with no slide */
struct pictures {
	int32_t w, h, px;
	bool left;
};

static lv_obj_tree_walk_res_t picture(lv_obj_t *obj, void *user)
{
	struct pictures *p = user;
	lv_area_t at;

	if (!lv_obj_check_type(obj, &lv_image_class))
		return LV_OBJ_TREE_WALK_NEXT;
	lv_obj_get_coords(obj, &at);
	if (lv_area_get_width(&at) == p->w && lv_area_get_height(&at) == p->h)
		p->px = LV_MAX(p->px, p->left ? -at.x1 : at.x1);
	return LV_OBJ_TREE_WALK_NEXT;
}

static void look(uint32_t now)
{
	if (s_look.frames++)
		s_look.gap = MAX(s_look.gap, (int)(now - s_look.last));
	else
		s_look.first = (int)(now - s_look.from);
	s_look.last = now;
}

/* A frame with a sheet on its way, up to the lift */
static void sheet_frame(lv_display_t *disp, uint32_t now)
{
	int ms = (int)(now - s_way.down), px = gone((uint32_t)ms), top = tr_sheet_top(), apart;

	if (top < 0 || (s_seen.moved < 0 && top >= lv_display_get_vertical_resolution(disp)))
		return;
	apart = top - place(px).y;
	if (s_seen.moved < 0) {
		s_seen.moved = ms;
		s_seen.finger = px;
		s_seen.behind = apart;
	}
	if (LV_ABS(apart) > MAX(1, s_way.speed * BEHIND_MS / 1000))
		s_seen.on = -1;
	else if (s_seen.on < 0)
		s_seen.on = ms;
	s_seen.most = MAX(s_seen.most, LV_ABS(apart));
	s_seen.sum += LV_ABS(apart);
	s_seen.last_px = apart;
	if (s_seen.frames++)
		s_seen.gap = MAX(s_seen.gap, (int)(now - s_seen.last));
	s_seen.last = now;
}

void finger_frame(lv_display_t *disp)
{
	struct pictures p = { lv_display_get_horizontal_resolution(disp),
			      lv_display_get_vertical_resolution(disp), -1, s_way.x1 < s_way.x0 };
	uint32_t now = osal_time_ms(), lift;

	if (s_look.ms)
		look(now);
	if (!s_way.busy)
		return;
	lift = (uint32_t)atomic_get(&s_way.lift);
	if (s_way.sheet) {
		if (!lift)
			sheet_frame(disp, now);
		return;
	}
	lv_obj_tree_walk(lv_display_get_screen_active(disp), picture, &p);
	if (p.px < 0 || (s_seen.moved < 0 && p.px == 0) || (s_way.tap && !lift))
		return;
	if (s_seen.moved < 0) {
		s_seen.moved = (int)(now - (s_way.tap ? lift : s_way.down));
		s_seen.page = p.px;
		s_seen.finger = s_way.tap ? 0 : gone(now - s_way.down);
	}
	if (lift && s_seen.glide < 0)
		s_seen.glide = (int)(now - lift);
	if (!lift || s_way.tap) {
		s_seen.frames++;
		if (s_seen.last)
			s_seen.gap = MAX(s_seen.gap, (int)(now - s_seen.last));
		if (!lift)
			s_seen.lag = MAX(s_seen.lag, gone(now - s_way.down) - p.px);
	}
	if (lift)
		s_seen.over = (int)(now - lift);
	s_seen.last = now;
}

void finger_poll(void)
{
	uint32_t lift = (uint32_t)atomic_get(&s_way.lift);

	if (s_look.ms && osal_time_ms() - s_look.from >= s_look.ms) {
		s_look.ms = 0;
		sim_echo("finger: none first_ms=%d frames=%d gap_ms=%d\n", s_look.first,
			 s_look.frames, s_look.gap);
	}
	if (!s_way.busy || !lift || osal_time_ms() - lift < OVER_MS)
		return;
	s_way.busy = false;
	if (s_way.sheet)
		sim_echo("finger: swipe moved_ms=%d finger_px=%d behind_px=%d frames=%d gap_ms=%d "
			 "most_px=%d mean_px=%d on_ms=%d last_px=%d\n",
			 s_seen.moved, s_seen.finger, s_seen.behind, s_seen.frames, s_seen.gap,
			 s_seen.most, s_seen.sum / MAX(s_seen.frames, 1), s_seen.on,
			 s_seen.last_px);
	else if (s_way.tap)
		sim_echo("finger: tap moved_ms=%d page_px=%d frames=%d gap_ms=%d over_ms=%d\n",
			 s_seen.moved, s_seen.page, s_seen.frames, s_seen.gap, s_seen.over);
	else
		sim_echo("finger: drag moved_ms=%d page_px=%d finger_px=%d frames=%d gap_ms=%d "
			 "lag_px=%d glide_ms=%d over_ms=%d\n",
			 s_seen.moved, s_seen.page, s_seen.finger, s_seen.frames, s_seen.gap,
			 s_seen.lag, s_seen.glide, s_seen.over);
}
