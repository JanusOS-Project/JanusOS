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
 *
 * A number that did not come up is -1: the page never moved.
 */
#include "finger.h"

#include "sim_cmd.h"

#include "osal/osal.h"

#include <zephyr/kernel.h>

#include <stdio.h>
#include <string.h>

#define EVERY_MS 5
/* A slide that is not seen to end within this is not looked at any longer */
#define OVER_MS 1000

static struct {
	struct k_timer timer;
	int x0, y0, x1, y1;
	/* px/s of a drag, whose way is all px long; how long a tap lasts, in ms */
	int speed, all, contact;
	bool tap, busy;
	/* When it went down, and up, 0 before */
	uint32_t down;
	atomic_t lift;
} s_way;

static struct {
	int moved, page, finger, frames, gap, lag, glide, over;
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
	int64_t px = (int64_t)s_way.speed * (ms / EVERY_MS * EVERY_MS) / 1000;

	return (int)MIN(px, s_way.all);
}

static void point(struct k_timer *timer)
{
	uint32_t now = osal_time_ms(), ms = now - s_way.down;
	int px = s_way.tap ? 0 : gone(ms);
	bool over = s_way.tap ? ms >= (uint32_t)s_way.contact : px == s_way.all;
	int x = s_way.x0, y = s_way.y0;

	if (s_way.all) {
		x += (s_way.x1 - x) * px / s_way.all;
		y += (s_way.y1 - y) * px / s_way.all;
	}
	screen_finger(x, y, !over);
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
	s_way.tap = sscanf(args, "tap %d %d %d", &s_way.x0, &s_way.y0, &s_way.contact) == 3;
	if (s_way.tap) {
		s_way.x1 = s_way.x0;
		s_way.y1 = s_way.y0;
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
	s_seen.frames = s_seen.gap = s_seen.lag = 0;
	s_seen.last = 0;
	atomic_clear(&s_way.lift);
	s_way.busy = true;
	s_way.down = osal_time_ms();
	screen_finger(s_way.x0, s_way.y0, true);
	k_timer_init(&s_way.timer, point, NULL);
	k_timer_start(&s_way.timer, K_MSEC(EVERY_MS), K_MSEC(EVERY_MS));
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
	if (s_way.tap)
		sim_echo("finger: tap moved_ms=%d page_px=%d frames=%d gap_ms=%d over_ms=%d\n",
			 s_seen.moved, s_seen.page, s_seen.frames, s_seen.gap, s_seen.over);
	else
		sim_echo("finger: drag moved_ms=%d page_px=%d finger_px=%d frames=%d gap_ms=%d "
			 "lag_px=%d glide_ms=%d over_ms=%d\n",
			 s_seen.moved, s_seen.page, s_seen.finger, s_seen.frames, s_seen.gap,
			 s_seen.lag, s_seen.glide, s_seen.over);
}
