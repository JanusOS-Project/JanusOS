// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * gui tests: the menu's honeycomb grid, arithmetic only, with nothing drawn. Where the cells are
 * and which one a point hits, that the first icon is in the middle of the screen, that a small
 * group stays there, or with the icon in the middle that it is told to rest with, and a large one
 * is panned, that all of them stay inside the rounded screen, how a pan or a throw ends at the
 * edges, and how the focus and a crown turn move.
 */

#include "harness.h"
#include "gui/honeycomb.h"

#include <stdlib.h>

static struct honey_node nodes[256];

static void check_view(struct honeycomb *h)
{
	struct honey_cell c;
	unsigned visible = 0;

	for (unsigned i = 0; i < h->count; i++) {
		int dx, dy;

		if (!honey_cell_at(h, i, &c))
			continue;
		visible++;
		CHECK(c.r <= 40);
		CHECK_EQ(honey_hit(h, c.x, c.y), (int)i);
		CHECK(c.x >= c.r && c.y >= c.r);
		CHECK(c.x + c.r <= h->width && c.y + c.r <= h->height);
		dx = h->corner - LV_MIN(c.x, h->width - c.x);
		dy = h->corner - LV_MIN(c.y, h->height - c.y);
		if (dx > 0 && dy > 0)
			CHECK(dx * dx + dy * dy <= (h->corner - c.r) * (h->corner - c.r));
	}
	CHECK(visible || !h->count);
	CHECK_EQ(honey_hit(h, -1, 0), -1);
	CHECK_EQ(honey_hit(h, 0, -1), -1);
	CHECK_EQ(honey_hit(h, h->width, h->height), -1);
}

static void check_edges(void)
{
	struct honeycomb h;
	struct honey_cell c, last;
	int radius;

	CHECK(honey_init(&h, 410, 494, 220, nodes, 61));
	CHECK(honey_cell_at(&h, 0, &last));
	CHECK_EQ(last.x, 205);
	CHECK_EQ(last.y, 247);
	radius = last.r;
	for (int i = 1; i <= 205; i++) {
		h.x = -i;
		CHECK(honey_cell_at(&h, 0, &c));
		CHECK(c.x <= last.x && c.x >= last.x - 1);
		CHECK(c.r <= last.r && c.r >= last.r - 1);
		last = c;
	}
	CHECK(last.x > 0 && last.r < radius / 2);
	h.x = 0;
	CHECK(honey_cell_at(&h, 1, &last));
	honey_zoom_at(&h, 6, last.x, last.y);
	CHECK(honey_cell_at(&h, 1, &c));
	CHECK(abs(c.x - last.x) <= 1 && abs(c.y - last.y) <= 1);
	CHECK_EQ(c.r, last.r);
	honey_zoom_at(&h, -6, last.x, last.y);
	CHECK(abs(h.x) <= 1 && abs(h.y) <= 1);
}

/* The first icon is in the middle of the screen for any number of them, and the others are where
 * they are with fewer. A group that is seen whole from there has icons of one size, and stays
 * there, whatever a finger does and at any smaller size; a larger one can be panned. */
static void check_group(void)
{
	static const struct {
		int width, height;
		unsigned most;
	} screens[] = { { 410, 494, 7 }, { 240, 240, 7 }, { 480, 480, 7 } };
	struct honeycomb h;
	struct honey_cell c, last = { 0 };

	for (unsigned k = 0; k < DC_ARRAY_SIZE(screens); k++) {
		for (unsigned n = 1; n <= 61; n++) {
			struct honey_cell now;

			CHECK(honey_init(&h, screens[k].width, screens[k].height, HONEY_NORMAL_ZOOM,
					 nodes, n));
			CHECK_EQ(h.fits, n <= screens[k].most);
			CHECK(honey_cell_at(&h, 0, &c));
			CHECK(c.x == h.width / 2 && c.y == h.height / 2);
			CHECK_EQ(c.r, honey_max_radius(&h));
			/* The last of the group before is where it was */
			CHECK(n < 2 || !last.r || honey_cell_at(&h, n - 2, &now));
			CHECK(n < 2 || !last.r || (now.x == last.x && now.y == last.y));
			if (!honey_cell_at(&h, n - 1, &last))
				last.r = 0;
			if (n > screens[k].most)
				continue;
			for (unsigned i = 0; i < n; i++) {
				CHECK(honey_cell_at(&h, i, &c));
				CHECK_EQ(c.r, honey_max_radius(&h));
			}
			for (int zoom = HONEY_OVERVIEW_ZOOM; zoom <= HONEY_NORMAL_ZOOM; zoom += 8) {
				honey_set_zoom(&h, zoom);
				h.x = 60;
				h.y = -40;
				honey_bound(&h, 0);
				CHECK(!h.x && !h.y);
			}
		}
		CHECK(honey_init(&h, screens[k].width, screens[k].height, HONEY_NORMAL_ZOOM, nodes,
				 screens[k].most + 1));
		CHECK(honey_cell_at(&h, 0, &c));
		CHECK(c.x == h.width / 2 && c.y == h.height / 2);
		h.x = -60;
		honey_bound(&h, 0);
		CHECK_EQ(h.x, -60);
	}
	/* Two stand side by side, the first one left; three with the third below them */
	CHECK(honey_init(&h, 410, 494, HONEY_NORMAL_ZOOM, nodes, 2));
	CHECK(honey_cell_at(&h, 1, &c));
	CHECK(c.x == 293 && c.y == 247);
	CHECK(honey_init(&h, 410, 494, HONEY_NORMAL_ZOOM, nodes, 3));
	CHECK(honey_cell_at(&h, 2, &c));
	CHECK(c.x == 249 && c.y == 323);
}

/* A finger that pulls such a group lets it go back, and a crown turn opens its first icon, which
 * stays in the middle for it, there and back when the turn is taken back */
static void check_group_motion(void)
{
	struct honeycomb h;
	struct honey_motion m = { 0 };
	struct honey_cell c;
	int last;

	CHECK(honey_init(&h, 410, 494, HONEY_NORMAL_ZOOM, nodes, 2));
	honey_grab(&h, &m, 0);
	honey_pan(&h, &m, -120, 30, 20);
	CHECK(h.x < -20 && h.x > -60 && h.y > 0);
	CHECK(!honey_resting(&h));
	/* The crown takes it on the way: no jump, and the first icon all the same */
	honey_release(&h, &m, 100);
	CHECK(honey_tick(&h, &m, 108));
	last = h.x;
	CHECK(last < -5);
	CHECK_EQ(honey_target(&h, &m), 0);
	honey_crown(&h, &m, 1, 205, 247, 108);
	CHECK(honey_tick(&h, &m, 112));
	CHECK(h.x >= last && h.x <= last * 3 / 4);
	CHECK(!honey_tick(&h, &m, 3000) || !honey_tick(&h, &m, 5000));
	honey_restore(&h, &m, 5000);
	CHECK(!honey_tick(&h, &m, 7000));
	CHECK(honey_resting(&h) && !h.x && !h.y);

	m = (struct honey_motion){ 0 };
	honey_crown(&h, &m, 7, 205, 247, 0);
	CHECK_EQ(honey_focus(&m), 0);
	for (uint32_t t = 4; honey_tick(&h, &m, t) && t < 1400; t += 4) {
		CHECK(honey_cell_at(&h, 0, &c));
		CHECK(c.x == 205 && c.y == 247);
	}
	CHECK_EQ(h.zoom, HONEY_MAX_ZOOM);
	honey_restore(&h, &m, 2000);
	for (uint32_t t = 2004; honey_tick(&h, &m, t) && t < 3400; t += 4) {
		CHECK(honey_cell_at(&h, 0, &c));
		CHECK(c.x == 205 && c.y == 247);
	}
	CHECK(honey_resting(&h));

	/* A larger group panned to another icon: that one opens, and a turn taken back halfway
	 * leaves the grid where it was, also once the zoom has turned round by itself */
	CHECK(honey_init(&h, 410, 494, HONEY_NORMAL_ZOOM, nodes, 19));
	m = (struct honey_motion){ 0 };
	h.x = -75;
	h.y = 13;
	CHECK_EQ(honey_target(&h, &m), 1);
	honey_crown(&h, &m, 4, 205, 247, 0);
	CHECK(honey_tick(&h, &m, 300));
	CHECK(h.zoom > HONEY_NORMAL_ZOOM + 42);
	honey_restore(&h, &m, 300);
	CHECK(honey_tick(&h, &m, 340));
	honey_crown(&h, &m, 1, 205, 247, 340);
	CHECK_EQ(honey_target(&h, &m), 1);
	CHECK(!honey_tick(&h, &m, 3000));
	CHECK(honey_resting(&h));
	CHECK_EQ(h.x, -75);
	CHECK_EQ(h.y, 13);
	/* Its slide to an icon stays where it is */
	honey_center(&h, 1);
	CHECK(honey_resting(&h));
	/* That of a group seen whole does not */
	CHECK(honey_init(&h, 410, 494, HONEY_NORMAL_ZOOM, nodes, 2));
	m = (struct honey_motion){ 0 };
	honey_center(&h, 1);
	CHECK_EQ(h.x, -88);
	CHECK(!honey_resting(&h));
	honey_restore(&h, &m, 0);
	last = h.x;
	for (uint32_t t = 8; honey_tick(&h, &m, t) && t < 1000; t += 8) {
		CHECK(h.x >= last && h.x <= 1);
		last = h.x;
	}
	CHECK(honey_resting(&h));
}

/* Whether the icon of a place is drawn in the middle of the screen, but for so many px */
static bool near_middle(const struct honeycomb *h, unsigned index, int off)
{
	struct honey_cell c;

	return honey_cell_at(h, index, &c) && LV_ABS(c.x - h->width / 2) <= off &&
	       LV_ABS(c.y - h->height / 2) <= off;
}

static bool in_middle(const struct honeycomb *h, unsigned index)
{
	return near_middle(h, index, 0);
}

/* A grid that rests with a place in the middle: a finger, a turn of the crown out and one in that
 * is taken back each leave it there, and a turn in opens that icon, out of the middle. What moves
 * is in whole px, and may be one off */
static void check_rest_motion(struct honeycomb *h, unsigned index)
{
	struct honey_motion m = { 0 };
	int cx = h->width / 2, cy = h->height / 2, zoom = HONEY_OVERVIEW_ZOOM + 20;
	struct honeycomb rest = *h;

	CHECK(honey_resting(h));
	CHECK(in_middle(h, index));
	CHECK_EQ(honey_target(h, &m), (int)index);
	check_view(h);
	for (int way = -1; way <= 1; way += 2) {
		honey_grab(h, &m, 0);
		honey_pan(h, &m, way * 90, 50, 20);
		honey_pan(h, &m, way * 30, 20, 40);
		CHECK((h->x - rest.x) * way > 20 && h->y > rest.y);
		honey_release(h, &m, 40);
		CHECK(honey_tick(h, &m, 60));
		CHECK_EQ(honey_target(h, &m), (int)index);
		for (uint32_t t = 64; honey_tick(h, &m, t) && t < 3000; t += 4) {
		}
		CHECK(!m.running && h->x == rest.x && h->y == rest.y);
	}

	honey_crown(h, &m, -8, cx, cy, 0);
	for (uint32_t t = 4; honey_tick(h, &m, t) && t < 4000; t += 4) {
		CHECK(in_middle(h, index));
		zoom = LV_MIN(zoom, h->zoom);
	}
	CHECK_EQ(zoom, HONEY_OVERVIEW_ZOOM);
	CHECK(honey_resting(h) && h->x == rest.x && h->y == rest.y);

	honey_crown(h, &m, 3, cx, cy, 0);
	for (uint32_t t = 4; honey_tick(h, &m, t) && t < 4000; t += 4)
		CHECK(near_middle(h, index, 1));
	CHECK(honey_resting(h) && h->x == rest.x && h->y == rest.y);

	honey_crown(h, &m, 7, cx, cy, 0);
	CHECK_EQ(honey_focus(&m), (int)index);
	for (uint32_t t = 4; honey_tick(h, &m, t) && t < 4000; t += 4)
		CHECK(near_middle(h, index, 1));
	CHECK_EQ(h->zoom, HONEY_MAX_ZOOM);
	CHECK(in_middle(h, index));
	honey_restore(h, &m, 4000);
	CHECK(!honey_tick(h, &m, 6000));
	CHECK(honey_resting(h) && h->x == rest.x && h->y == rest.y);
}

/* Any icon can be the one in the middle at rest, of a group that is seen whole as of a larger one:
 * the one comes back to it from anywhere, the other is there wherever it is panned */
static void check_rest(void)
{
	static const int screens[][2] = { { 410, 494 }, { 412, 496 }, { 240, 240 } };
	struct honeycomb h;
	struct honey_motion m;

	for (unsigned k = 0; k < DC_ARRAY_SIZE(screens); k++) {
		int w = screens[k][0], height = screens[k][1];

		for (unsigned n = 1; n <= 7; n++) {
			for (unsigned i = 0; i < n; i++) {
				CHECK(honey_init(&h, w, height, HONEY_NORMAL_ZOOM, nodes, n));
				CHECK(h.fits && honey_resting(&h));
				/* It says where to, and moves nothing by itself */
				honey_rest_with(&h, i);
				honey_rest_with(&h, n);
				CHECK(!h.x && !h.y);
				CHECK_EQ(honey_resting(&h), i == 0);
				m = (struct honey_motion){ 0 };
				honey_restore(&h, &m, 0);
				CHECK(!honey_tick(&h, &m, 2000));
				check_rest_motion(&h, i);
				for (int zoom = HONEY_OVERVIEW_ZOOM; zoom <= HONEY_NORMAL_ZOOM;
				     zoom += 8) {
					honey_set_zoom(&h, zoom);
					h.x = 60;
					h.y = -40;
					honey_bound(&h, 0);
					CHECK(in_middle(&h, i));
				}
			}
		}
		for (unsigned i = 0; i < 19; i++) {
			CHECK(honey_init(&h, w, height, HONEY_NORMAL_ZOOM, nodes, 19));
			CHECK(!h.fits);
			honey_rest_with(&h, 3);
			honey_center(&h, i);
			CHECK(honey_resting(&h));
			/* The border takes none of it back, for the ones at the rim either */
			honey_bound(&h, 0);
			CHECK(in_middle(&h, i));
			h.x += i ? 0 : 20;
			honey_bound(&h, 0);
			CHECK(honey_resting(&h) && in_middle(&h, i) == (i > 0));
		}
	}
}

/* No icon is larger than the largest, at any zoom and place; the one in the middle is, from the
 * normal zoom on */
static void check_sizes(void)
{
	static const int screens[][2] = { { 410, 494 }, { 240, 240 } };

	for (unsigned k = 0; k < 2; k++) {
		int max = 0;

		for (int zoom = HONEY_OVERVIEW_ZOOM; zoom <= HONEY_MAX_ZOOM; zoom += 4) {
			struct honeycomb h;
			struct honey_cell c;

			CHECK(honey_init(&h, screens[k][0], screens[k][1], zoom, nodes, 61));
			max = max ? max : honey_max_radius(&h);
			CHECK_EQ(honey_max_radius(&h), max);
			CHECK(honey_cell_at(&h, 0, &c));
			CHECK(zoom >= HONEY_NORMAL_ZOOM ? c.r == max : c.r <= max);
			CHECK(zoom > HONEY_OVERVIEW_ZOOM || c.r < max * 2 / 3);
			for (int x = -90; x <= 90; x += 45) {
				h.x = x;
				honey_bound(&h, 0);
				for (unsigned i = 0; i < h.count; i++)
					CHECK(!honey_cell_at(&h, i, &c) || c.r <= max);
			}
		}
	}
}

static void check_motion(void)
{
	struct honeycomb a, b;
	struct honey_motion slow, fast;
	struct honey_cell c;
	uint32_t start = UINT32_MAX - 48;
	int x;

	CHECK(honey_init(&a, 410, 494, 220, nodes, 61));
	honey_grab(&a, &slow, start);
	honey_pan(&a, &slow, 20, -6, start + 20);
	honey_pan(&a, &slow, 20, -6, start + 40);
	CHECK_EQ(a.x, 40);
	CHECK_EQ(a.y, -12);
	honey_release(&a, &slow, start + 40);
	b = a;
	fast = slow;
	for (unsigned i = 1; i <= 16; i++) {
		for (unsigned k = 1; k <= 4; k++)
			honey_tick(&b, &fast, start + 40 + (i - 1) * 32 + k * 8);
		honey_tick(&a, &slow, start + 40 + i * 32);
		CHECK_EQ(a.x, b.x);
		CHECK_EQ(a.y, b.y);
	}
	CHECK(a.x > 40 && a.y < -12);
	x = a.x;
	honey_grab(&a, &slow, 600);
	CHECK(!honey_tick(&a, &slow, 620));
	CHECK_EQ(a.x, x);
	honey_pan(&a, &slow, -5, 0, 640);
	honey_release(&a, &slow, 800);
	CHECK(!honey_tick(&a, &slow, 820));
	CHECK_EQ(a.x, x - 5);

	/* Resist the edge, then spring back without a discontinuity. */
	honey_grab(&a, &slow, 900);
	honey_pan(&a, &slow, 410, 494, 950);
	b = a;
	honey_bound(&b, 0);
	CHECK(a.x > b.x && a.y > b.y);
	honey_release(&a, &slow, 1100);
	for (int i = 1; i <= 80; i++)
		honey_tick(&a, &slow, 1100 + i * 16);
	CHECK(!slow.running);
	b = a;
	honey_bound(&b, 0);
	CHECK(abs(a.x - b.x) <= 1 && abs(a.y - b.y) <= 1);
	check_view(&a);

	CHECK(honey_init(&a, 410, 494, 220, nodes, 61));
	CHECK(honey_cell_at(&a, 1, &c));
	honey_crown(&a, &slow, 2, c.x, c.y, 0);
	CHECK(honey_tick(&a, &slow, 80));
	CHECK(a.zoom > 220 && a.zoom < 271);
	honey_crown(&a, &slow, -2, c.x, c.y, 80);
	for (int i = 6; i < 80; i++)
		honey_tick(&a, &slow, i * 16);
	CHECK_EQ(a.zoom, 220);
	CHECK(!slow.running);
	CHECK(abs(a.x) <= 1 && abs(a.y) <= 1);
}

static void check_focus(void)
{
	struct honeycomb h;
	struct honey_motion m = { 0 };
	struct honey_cell c;
	CHECK(honey_init(&h, 410, 494, 220, nodes, 61));
	h.x = -75;
	h.y = 13;
	CHECK_EQ(honey_nearest(&h), 1);
	/* A short fast roll never commits. */
	honey_crown(&h, &m, 3, 205, 247, 0);
	CHECK_EQ(honey_focus(&m), -1);
	CHECK(honey_tick(&h, &m, 140));
	CHECK(h.zoom > 250 && h.zoom < 297);
	CHECK(!honey_tick(&h, &m, 900));
	CHECK_EQ(h.zoom, HONEY_NORMAL_ZOOM);

	/* Slow phases across tick wrap. A phase every 240 ms must
	 * advance monotonically, even after a longer pause at the start. */
	uint32_t now = UINT32_MAX - 1300;
	for (int i = 0; i < 18; i++) {
		int before = h.zoom;
		honey_rotate(&h, &m, 1, 205, 247, now);
		now += i < 2 ? 520 : 240;
		CHECK(honey_tick(&h, &m, now));
		CHECK(h.zoom > before);
		CHECK_EQ(honey_focus(&m), -1);
	}
	/* Adjacent phases straddle 70% of the visible screen width. */
	CHECK(honey_cell_at(&h, 1, &c));
	CHECK(20 * honey_radius(&h, c.r, honey_preview_progress(m.zoom.target / GUI_FOLLOW_ONE)) <
	      7 * h.width);
	honey_rotate(&h, &m, 1, 205, 247, now);
	CHECK(20 * honey_radius(&h, c.r, honey_preview_progress(m.zoom.target / GUI_FOLLOW_ONE)) >=
	      7 * h.width);
	CHECK_EQ(honey_focus(&m), 1);
	honey_tick(&h, &m, now + 90);
	honey_rotate(&h, &m, -1, 205, 247, now + 90);
	CHECK_EQ(honey_focus(&m), -1);
	CHECK(!honey_tick(&h, &m, now + 1400));
	CHECK_EQ(h.zoom, HONEY_NORMAL_ZOOM);

	honey_crown(&h, &m, 5, 205, 247, 0);
	honey_rotate(&h, &m, -1, 205, 247, 40);
	CHECK_EQ(honey_focus(&m), 1);
	CHECK(!honey_tick(&h, &m, 1000));
	CHECK_EQ(h.zoom, HONEY_MAX_ZOOM);
	CHECK(honey_cell_at(&h, 1, &c));
	CHECK_EQ(c.x, 205);
	CHECK_EQ(c.y, 247);
	honey_restore(&h, &m, 1000);
	CHECK(!honey_tick(&h, &m, 1500));
	CHECK_EQ(h.zoom, HONEY_NORMAL_ZOOM);
	/* An overview has no size of its own: it is where the crown has it, for a while after the
	 * last turn, and then the grid goes back by itself */
	honey_crown(&h, &m, -6, 205, 247, 1600);
	CHECK(honey_tick(&h, &m, 2780));
	CHECK_EQ(h.zoom, 142);
	honey_crown(&h, &m, -1, 205, 247, 2790);
	CHECK(honey_tick(&h, &m, 3900));
	CHECK_EQ(h.zoom, 129);
	CHECK(!honey_tick(&h, &m, 4500));
	CHECK_EQ(h.zoom, HONEY_NORMAL_ZOOM);
	/* From there one turn goes past the normal size, which is no stop */
	honey_crown(&h, &m, -6, 205, 247, 4600);
	CHECK(honey_tick(&h, &m, 5200));
	honey_crown(&h, &m, 8, 205, 247, 5210);
	CHECK(honey_tick(&h, &m, 5500));
	CHECK(h.zoom > 250);
	CHECK(!honey_tick(&h, &m, 6600));
	CHECK_EQ(h.zoom, HONEY_NORMAL_ZOOM);
	for (int turn = -1; turn <= 1; turn += 2) {
		honey_crown(&h, &m, turn, 205, 247, 550);
		CHECK(honey_tick(&h, &m, 620));
		honey_grab(&h, &m, 620);
		honey_pan(&h, &m, 12, 0, 660);
		honey_release(&h, &m, 770);
		CHECK(!honey_tick(&h, &m, 800));
		CHECK(!honey_resting(&h));
		honey_restore(&h, &m, 800);
		CHECK(!honey_tick(&h, &m, 1240));
		CHECK(honey_resting(&h));
		CHECK_EQ(h.zoom, HONEY_NORMAL_ZOOM);
	}
	honey_crown(&h, &m, -5, 205, 247, 1300);
	CHECK(honey_tick(&h, &m, 2000));
	/* Restored before that is over, at the speed it has */
	honey_crown(&h, &m, 1, 205, 247, 2050);
	CHECK(honey_tick(&h, &m, 2120));
	honey_restore(&h, &m, 2120);
	CHECK(!honey_tick(&h, &m, 2700));
	CHECK_EQ(h.zoom, HONEY_NORMAL_ZOOM);
}

/* The grid under a crown turned slowly: larger at every scan of the panel, from the first detent
 * on until the icon opens */
static void check_even(void)
{
	struct honeycomb h;
	struct honey_motion m = { 0 };
	int zoom;

	CHECK(honey_init(&h, 410, 494, 220, nodes, 61));
	zoom = h.zoom;
	for (int t = 0; t < 1300; t++) {
		/* A detent each 250 ms, its four contacts 8 ms apart */
		if (t % 250 < 32 && t % 250 % 8 == 0)
			honey_rotate(&h, &m, 1, 205, 247, (uint32_t)t);
		if (t % 35 || t < 35)
			continue;
		honey_tick(&h, &m, (uint32_t)t);
		CHECK(h.zoom > zoom);
		CHECK(h.zoom - zoom <= 10);
		zoom = h.zoom;
	}
	CHECK_EQ(honey_focus(&m), 0);
}

/* What a turn says it moved: its phases within the stops, and nothing at a stop already
 * reached, while a drag is on, or for no phases at all. A turn after the last one's tracking
 * ran out starts over from the zoom the grid came to rest at, and still reports its own phases */
static void check_turn_delta(void)
{
	struct honeycomb h;
	struct honey_motion m = { 0 };

	CHECK(honey_init(&h, 410, 494, 220, nodes, 61));
	CHECK_EQ(honey_rotate(&h, &m, 0, 205, 247, 0), 0);
	/* A drag owns the motion: a turn moves nothing and says so */
	honey_grab(&h, &m, 0);
	CHECK_EQ(honey_rotate(&h, &m, 4, 205, 247, 0), 0);
	honey_release(&h, &m, 0);
	CHECK(!honey_tick(&h, &m, 600));
	CHECK_EQ(honey_rotate(&h, &m, 2, 205, 247, 600), 2);
	CHECK_EQ(m.progress, 2);
	CHECK_EQ(honey_rotate(&h, &m, -3, 205, 247, 616), -3);
	CHECK_EQ(m.progress, -1);
	/* The stops take what is left to them, and then nothing */
	CHECK_EQ(honey_rotate(&h, &m, 29, 205, 247, 632), 29);
	CHECK_EQ(m.progress, 28);
	CHECK_EQ(honey_rotate(&h, &m, 4, 205, 247, 648), 0);
	CHECK_EQ(honey_rotate(&h, &m, -1, 205, 247, 664), -1);
	CHECK_EQ(honey_rotate(&h, &m, -80, 205, 247, 680), -59);
	CHECK_EQ(m.progress, -32);
	CHECK_EQ(honey_rotate(&h, &m, -4, 205, 247, 696), 0);
	CHECK_EQ(m.progress, -32);
	CHECK_EQ(honey_rotate(&h, &m, 1, 205, 247, 712), 1);
	CHECK_EQ(m.progress, -31);
	/* Tracking over, the grid back at its size: a turn starts from there, and still reports its
	 * own phases; the stop takes what is left to it */
	CHECK(!honey_tick(&h, &m, 2600));
	CHECK_EQ(h.zoom, HONEY_NORMAL_ZOOM);
	CHECK(!m.zooming);
	CHECK_EQ(honey_rotate(&h, &m, 3, 205, 247, 2600), 3);
	CHECK_EQ(m.progress, 3);
	CHECK_EQ(honey_rotate(&h, &m, 80, 205, 247, 2600), 25);
	CHECK_EQ(m.progress, 28);
	/* The same at the open stop: the progress of a fresh turn is the one the zoom says */
	CHECK(!honey_tick(&h, &m, 3900));
	CHECK_EQ(h.zoom, HONEY_MAX_ZOOM);
	CHECK(!m.zooming);
	CHECK_EQ(honey_rotate(&h, &m, 1, 205, 247, 3900), 0);
	CHECK_EQ(honey_rotate(&h, &m, -2, 205, 247, 3900), -2);
	CHECK_EQ(m.progress, 26);
}

void test_honeycomb(void)
{
	static const unsigned sizes[] = { 0, 1, 2, 3, 4, 16, 32, 61, 64, 128, 256 };
	static const int zoom[] = { 116, 220, 400 };
	const struct honey_motion still = { 0 };
	struct honeycomb h;
	struct honey_cell c;

	CHECK(!honey_init(&h, 0, 494, 220, nodes, 1));
	CHECK(!honey_init(&h, 410, 494, 220, NULL, 4));
	for (unsigned k = 0; k < DC_ARRAY_SIZE(sizes); k++) {
		for (unsigned z = 0; z < DC_ARRAY_SIZE(zoom); z++) {
			CHECK(honey_init(&h, 410, 494, zoom[z], nodes, sizes[k]));
			CHECK(!honey_cell_at(&h, h.count, &c));
			CHECK_EQ(honey_target(&h, &still), h.count ? 0 : -1);
			check_view(&h);
			for (int j = 0; j < 4; j++) {
				h.x = j & 1 ? -10000 : 10000;
				h.y = j & 2 ? -10000 : 10000;
				honey_bound(&h, 0);
				check_view(&h);
			}
		}
		printf("honeycomb %u items, three zoom levels, four corners\n", sizes[k]);
	}
	check_edges();
	check_group();
	check_group_motion();
	check_rest();
	check_sizes();
	check_motion();
	check_focus();
	check_even();
	check_turn_delta();
}
