// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The honeycomb grid's arithmetic, in integers: the lattice, the lens at the edge of the screen,
 * and the motion under a finger and the crown.
 */
#include "gui/honeycomb.h"
#include "gui/transition.h"

#include <stdlib.h>

static int min(int a, int b)
{
	return a < b ? a : b;
}

static int clamp(int x, int low, int high)
{
	return x < low ? low : min(x, high);
}

static int rounded(int x, int divisor)
{
	return (x + (x < 0 ? -divisor / 2 : divisor / 2)) / divisor;
}

static void project(struct honeycomb *h, unsigned axis, int value)
{
	if (value < h->lo[axis])
		h->lo[axis] = value;
	if (value > h->hi[axis])
		h->hi[axis] = value;
}

#define PREVIEW_START (HONEY_NORMAL_ZOOM + 42)

int honey_preview_progress(int zoom)
{
	int travel = HONEY_MAX_ZOOM - PREVIEW_START;
	return clamp(zoom - PREVIEW_START, 0, travel) * (TR_ONE * 2 / 3) / travel;
}

int honey_preview_speed(const struct honey_motion *m)
{
	int64_t speed = (int64_t)m->zoom.speed * 1000 * (TR_ONE * 2 / 3);

	if (!m->zooming || m->zoom.pos <= PREVIEW_START * GUI_FOLLOW_ONE)
		return 0;
	return (int)(speed / (HONEY_MAX_ZOOM - PREVIEW_START) / 65536);
}

int honey_radius(const struct honeycomb *h, int initial, int progress)
{
	int diagonal = lv_sqrt32(h->width * h->width + h->height * h->height) + 2;
	return initial + (diagonal / 2 - initial) * progress / TR_ONE;
}

static int normal_pitch(const struct honeycomb *h)
{
	return rounded(min(h->width, h->height) * HONEY_NORMAL_ZOOM, 1024);
}

static int tile_radius(int pitch)
{
	return rounded(pitch * 45, 100);
}

static void spacing(struct honeycomb *h, int zoom)
{
	int extra;

	h->zoom = clamp(zoom, 116, HONEY_MAX_ZOOM);
	/* Leave room around the aperture as it replaces the focused tile.
	 * Use the same projected spacing for painting and hit testing. */
	extra = h->zoom > PREVIEW_START ? h->zoom - PREVIEW_START : 0;
	h->pitch = rounded(min(h->width, h->height) * (h->zoom + 2 * extra), 1024);
}

/* The first place is in the middle, whatever is around it. A group that is seen whole from there at
 * the normal size, clear of the lens at the edge, is not panned. A larger one is. */
static void measure_group(struct honeycomb *h)
{
	int far[2] = { 0 };
	int normal = normal_pitch(h);

	for (unsigned i = 0; i < h->count; i++) {
		int x = h->nodes[i].x, y = h->nodes[i].y;

		far[0] = LV_MAX(far[0], abs(x));
		far[1] = LV_MAX(far[1], abs(y));
		project(h, 0, x);
		project(h, 1, y);
		project(h, 2, x * 222 + y * 128);
		project(h, 3, x * 222 - y * 128);
	}
	h->fits = rounded(far[0] * normal, 256) <= h->width / 2 - normal &&
		  rounded(far[1] * normal, 256) <= h->height / 2 - normal;
}

bool honey_init(struct honeycomb *h, int width, int height, int zoom, struct honey_node *nodes,
		unsigned count)
{
	/* Clockwise from the place at the right: two icons stand side by side */
	static const int8_t dirs[][2] = { { -1, 1 }, { -1, 0 }, { 0, -1 },
					  { 1, -1 }, { 1, 0 },	{ 0, 1 } };
	unsigned i = 0;

	if (!h || width < 64 || height < 64 || width > 2048 || height > 2048 || count > 4096 ||
	    (!nodes && count))
		return false;
	*h = (struct honeycomb){ .width = width,
				 .height = height,
				 .nodes = nodes,
				 .count = count,
				 .corner = min(width, height) / 6 };
	spacing(h, zoom);
	if (!count)
		return true;
	nodes[i++] = (struct honey_node){ 0, 0 };
	for (int ring = 1; i < count; ring++) {
		int q = ring, r = 0;

		for (int d = 0; d < 6; d++)
			for (int j = 0; j < ring && i < count; j++) {
				nodes[i++] = (struct honey_node){ (2 * q + r) * 128, r * 222 };
				q += dirs[d][0];
				r += dirs[d][1];
			}
	}
	measure_group(h);
	return true;
}

/* A quadratic displacement has zero slope where the regular grid ends.
 * Both axes compress independently. A corner also clips to the round bezel. */
static int bend(int x, int size, int band)
{
	int depth = band - min(x, size - x);
	int pull;

	if (depth <= 0)
		return x;
	pull = rounded(depth * depth, 4 * band);
	return x < size / 2 ? x + pull : x - pull;
}

int honey_max_radius(const struct honeycomb *h)
{
	return tile_radius(normal_pitch(h));
}

static int circle_limit(int dx, int dy, int radius)
{
	int low = 0, high = radius, square = dx * dx + dy * dy;

	if (square >= radius * radius)
		return 0;
	while (low + 1 < high) {
		int mid = (low + high) / 2;

		if (mid * mid >= square)
			high = mid;
		else
			low = mid;
	}
	return radius - high;
}

bool honey_cell_at(const struct honeycomb *h, unsigned i, struct honey_cell *out)
{
	int x, y, mx, my, edge, band, depth, r, limit;

	if (!h || !out || i >= h->count)
		return false;
	x = h->width / 2 + h->x + rounded(h->nodes[i].x * h->pitch, 256);
	y = h->height / 2 + h->y + rounded(h->nodes[i].y * h->pitch, 256);
	edge = min(min(x, h->width - x), min(y, h->height - y));
	band = min(h->pitch, normal_pitch(h));
	if (edge < -band / 4)
		return false;
	/* Above the normal field size the spacing grows, while the
	 * focused page takes over from its icon at native resolution. */
	r = tile_radius(band);
	if (edge < band) {
		depth = (band - edge) * 256 / band;
		r -= rounded(r * depth * depth * 3, 4 * 256 * 256);
		if (r < 3)
			return false;
		x = bend(x, h->width, band);
		y = bend(y, h->height, band);
	}
	mx = min(x, h->width - x);
	my = min(y, h->height - y);
	limit = min(mx, my);
	if (mx < h->corner && my < h->corner)
		limit = circle_limit(h->corner - mx, h->corner - my, h->corner);
	r = min(r, limit);
	if (r < 3)
		return false;
	*out = (struct honey_cell){ x, y, r };
	return true;
}

int honey_hit(const struct honeycomb *h, int x, int y)
{
	if (!h || x < 0 || y < 0 || x >= h->width || y >= h->height)
		return -1;
	for (unsigned i = 0; i < h->count; i++) {
		struct honey_cell c;
		int dx, dy;

		if (!honey_cell_at(h, i, &c))
			continue;
		dx = x - c.x;
		dy = y - c.y;
		if (dx * dx + dy * dy <= c.r * c.r)
			return (int)i;
	}
	return -1;
}

void honey_center(struct honeycomb *h, unsigned index)
{
	if (!h || index >= h->count)
		return;
	h->x = -rounded(h->nodes[index].x * h->pitch, 256);
	h->y = -rounded(h->nodes[index].y * h->pitch, 256);
}

void honey_rest_with(struct honeycomb *h, unsigned index)
{
	if (h && index < h->count)
		h->rest = index;
}

/* Where the grid is with the place it rests with in the middle */
static struct honeycomb at_rest(const struct honeycomb *h)
{
	struct honeycomb g = *h;

	g.x = g.y = 0;
	honey_center(&g, h->rest);
	return g;
}

int honey_nearest(const struct honeycomb *h)
{
	int best = -1, distance = INT32_MAX;
	if (!h)
		return -1;
	for (unsigned i = 0; i < h->count; i++) {
		struct honey_cell c;
		int x, y, d;
		if (!honey_cell_at(h, i, &c))
			continue;
		x = c.x - h->width / 2;
		y = c.y - h->height / 2;
		d = x * x + y * y;
		if (d < distance) {
			distance = d;
			best = i;
		}
	}
	return best;
}

/* With an incomplete outer ring, a corner of the six-sided bound
 * can fall between the last two nodes at high magnification. Apply
 * the smallest translation that keeps a real node inside the bezel. */
static void keep_visible(struct honeycomb *h)
{
	int distance = INT32_MAX, dx = 0, dy = 0;
	int mx = h->width / 2 - h->corner;
	int my = h->height / 2 - h->corner;

	for (unsigned i = 0; i < h->count; i++) {
		int x = h->x + rounded(h->nodes[i].x * h->pitch, 256);
		int y = h->y + rounded(h->nodes[i].y * h->pitch, 256);
		int a = clamp(x, -mx, mx) - x;
		int b = clamp(y, -my, my) - y;
		int d = abs(a) + abs(b);

		if (!d)
			return;
		if (d < distance) {
			distance = d;
			dx = a;
			dy = b;
		}
	}
	h->x += dx;
	h->y += dy;
}

/* How far the grid may be panned towards a limit of the group. One that is seen whole stays where
 * it rests, and gives way as it grows, evenly up to where a page starts to show: it ends on that
 * page's icon. */
static int reach(const struct honeycomb *h, int rest, int limit)
{
	int range = PREVIEW_START - HONEY_NORMAL_ZOOM;
	int way = clamp(h->zoom - HONEY_NORMAL_ZOOM, 0, range);

	return h->fits ? rest + (limit - rest) * way / range : limit;
}

/* The two sloping sides of the hexagon matter: a rectangular pan range
 * lets a diagonal fling leave the entire group outside the viewport. */
void honey_bound(struct honeycomb *h, int extra)
{
	struct honeycomb rest;
	int x, y;

	if (!h)
		return;
	rest = at_rest(h);
	extra = clamp(extra, 0, h->pitch);
	x = clamp(h->x, reach(h, rest.x, -rounded(h->hi[0] * h->pitch, 256)) - extra,
		  reach(h, rest.x, -rounded(h->lo[0] * h->pitch, 256)) + extra);
	y = clamp(h->y, reach(h, rest.y, -rounded(h->hi[1] * h->pitch, 256)) - extra,
		  reach(h, rest.y, -rounded(h->lo[1] * h->pitch, 256)) + extra);
	for (int axis = 2; axis < 4; axis++) {
		int sign = axis == 2 ? 1 : -1;
		int v = 222 * x + sign * 128 * y;
		int mid = 222 * rest.x + sign * 128 * rest.y;
		int lo = reach(h, mid, -rounded((h->hi[axis] / 128) * h->pitch, 2)) - 256 * extra;
		int hi = reach(h, mid, -rounded((h->lo[axis] / 128) * h->pitch, 2)) + 256 * extra;
		int delta = v - clamp(v, lo, hi);

		x -= rounded(delta * 222, 222 * 222 + 128 * 128);
		y -= rounded(delta * sign * 128, 222 * 222 + 128 * 128);
	}
	h->x = x;
	h->y = y;
	if (!extra && h->zoom > HONEY_NORMAL_ZOOM)
		keep_visible(h);
}

void honey_zoom_at(struct honeycomb *h, int steps, int x, int y)
{
	int before;

	if (!h || !h->pitch)
		return;
	before = h->pitch;
	spacing(h, h->zoom + clamp(steps, -32, 32) * 12);
	x = clamp(x, 0, h->width) - h->width / 2;
	y = clamp(y, 0, h->height) - h->height / 2;
	h->x = x + rounded((h->x - x) * h->pitch, before);
	h->y = y + rounded((h->y - y) * h->pitch, before);
	honey_bound(h, 0);
}

void honey_set_zoom(struct honeycomb *h, int zoom)
{
	spacing(h, zoom);
}

#define FP	256
#define TICK_MS 4

void honey_grab(struct honeycomb *h, struct honey_motion *m, uint32_t now)
{
	*m = (struct honey_motion){
		.px = h->x * FP, .py = h->y * FP, .last = now, .moved = now, .dragging = true
	};
}

static int velocity(int v, int distance, unsigned dt)
{
	/* Low-pass the measured velocity over about 24 ms. */
	int sample = clamp(distance * FP / (int)dt, -3 * FP, 3 * FP);

	return (v * 24 + sample * (int)dt) / (24 + (int)dt);
}

static int resist(int delta, int pitch)
{
	int range = pitch * 2 / 3;

	return delta * range / (range + abs(delta));
}

void honey_pan(struct honeycomb *h, struct honey_motion *m, int dx, int dy, uint32_t now)
{
	unsigned dt = now - m->last;
	int x, y;

	if (!m->dragging || (!dx && !dy))
		return;
	dx = clamp(dx, -h->width, h->width);
	dy = clamp(dy, -h->height, h->height);
	if (dt > 96) {
		m->vx = m->vy = 0;
		dt = 32;
	}
	dt = dt ? dt : 1;
	m->last = m->moved = now;
	m->vx = velocity(m->vx, dx, dt);
	m->vy = velocity(m->vy, dy, dt);
	m->px += dx * FP;
	m->py += dy * FP;
	x = h->x = rounded(m->px, FP);
	y = h->y = rounded(m->py, FP);
	honey_bound(h, 0);
	h->x += resist(x - h->x, h->pitch);
	h->y += resist(y - h->y, h->pitch);
}

void honey_release(const struct honeycomb *h, struct honey_motion *m, uint32_t now)
{
	if (!m->dragging)
		return;
	if (now - m->moved > 64)
		m->vx = m->vy = 0;
	m->last = now;
	m->dragging = false;
	m->running = true;
	/* The first step uses the visible position after edge resistance. */
	m->px = h->x * FP;
	m->py = h->y * FP;
}

/* One detent has four phases. The central grid sits at zero. Crossing it
 * does not consume a turn or stop a continuous gesture. */
#define OVERVIEW_PHASES 32
#define OPEN_PHASES	28
/* How long an overview stays once the crown is still, in ms: long enough to look for an icon */
#define OVERVIEW_MS 1200

/* The grid has no marks for the eye to hold on to, so an even motion counts for more than a close
 * one: a slow turn is as smooth as a fast one */
static const struct gui_follow_pace s_pace = { .share = 250, .least = 240, .most = 780 };

/* Where a grid is at each zoom is settled as it leaves its size, and stays so until it is back at
 * it, whatever the crown does in between: a turn taken back ends where it started */
static void begin_zoom(const struct honeycomb *h, struct honey_motion *m, int x, int y,
		       uint32_t now)
{
	if (!m->pitch) {
		struct honeycomb bounded = *h;

		/* What a finger has pulled past the border goes back meanwhile */
		honey_bound(&bounded, 0);
		*m = (struct honey_motion){ .px = (h->x - bounded.x) * FP,
					    .py = (h->y - bounded.y) * FP,
					    .origin_x = bounded.x,
					    .origin_y = bounded.y,
					    .pitch = h->pitch,
					    .focus_x = clamp(x, 0, h->width) - h->width / 2,
					    .focus_y = clamp(y, 0, h->height) - h->height / 2,
					    .anchor = honey_target(h, m),
					    .anchor_zoom = LV_MAX(h->zoom, PREVIEW_START) };
	}
	m->last = m->moved = now;
	m->progress = 0;
	m->running = m->zooming = true;
	m->dragging = m->tracking = m->opens = false;
	gui_follow_set(&m->zoom, h->zoom * GUI_FOLLOW_ONE);
}

bool honey_resting(const struct honeycomb *h)
{
	struct honeycomb rest = at_rest(h);

	return h->zoom == HONEY_NORMAL_ZOOM && (!h->fits || (h->x == rest.x && h->y == rest.y));
}

void honey_restore(struct honeycomb *h, struct honey_motion *m, uint32_t now)
{
	int32_t speed = m->zooming ? m->zoom.speed : 0;

	if (!m->pitch && h->zoom == HONEY_NORMAL_ZOOM) {
		/* Its place alone: back as a finger lets go of it */
		honey_grab(h, m, now);
		honey_release(h, m, now);
		return;
	}
	/* On from the speed a turn has it at */
	begin_zoom(h, m, h->width / 2, h->height / 2, now);
	m->zoom.speed = speed;
	gui_follow_aim(&m->zoom, HONEY_NORMAL_ZOOM * GUI_FOLLOW_ONE, now);
}

int honey_rotate(struct honeycomb *h, struct honey_motion *m, int phases, int x, int y,
		 uint32_t now)
{
	int range, span, radius, before, target;
	if (!phases || m->dragging)
		return 0;
	if (m->zooming)
		honey_tick(h, m, now);
	if (!m->zooming || !m->tracking) {
		begin_zoom(h, m, x, y, now);
		m->progress = h->zoom < HONEY_NORMAL_ZOOM ?
				      rounded((h->zoom - HONEY_NORMAL_ZOOM) * OVERVIEW_PHASES,
					      HONEY_NORMAL_ZOOM - HONEY_OVERVIEW_ZOOM) :
				      rounded((h->zoom - HONEY_NORMAL_ZOOM) * OPEN_PHASES,
					      HONEY_MAX_ZOOM - HONEY_NORMAL_ZOOM);
		/* Give a slow first turn time to reach the next contact. */
		m->quiet_ms = abs(clamp(phases, -8, 8)) > 4 ? 360 : 680;
	} else {
		/* Follow the actual cadence, including irregular slow turns.
		 * Decay gradually when two contacts arrive in one GUI frame. */
		int interval = (int)(now - m->moved);
		int pause = clamp(2 * interval + 140, 320, 1000);
		m->quiet_ms = (uint32_t)clamp(pause, (int)m->quiet_ms * 3 / 4, 1000);
	}
	/* How far this turn moved the progress, for the feedback of a turn: from here on, so
	 * that a turn starting over measures from the zoom the grid came to rest at. */
	before = m->progress;
	m->progress = clamp(m->progress + clamp(phases, -80, 80), -OVERVIEW_PHASES, OPEN_PHASES);
	if (m->progress < 0)
		m->quiet_ms = OVERVIEW_MS;
	range = m->progress < 0 ? OVERVIEW_PHASES : OPEN_PHASES;
	span = m->progress < 0 ? HONEY_NORMAL_ZOOM - HONEY_OVERVIEW_ZOOM :
				 HONEY_MAX_ZOOM - HONEY_NORMAL_ZOOM;
	target = HONEY_NORMAL_ZOOM + rounded(span * m->progress, range);
	gui_follow_turn(&m->zoom, target * GUI_FOLLOW_ONE, phases, now);
	/* Use the aperture at the requested zoom, not the one that follows it
	 * or the direction of the last encoder pulse. */
	radius = honey_radius(h, tile_radius(normal_pitch(h)), honey_preview_progress(target));
	m->opens = 2 * radius * 10 >= 7 * min(h->width, h->height);
	m->tracking = true;
	m->moved = now;
	return m->progress - before;
}

void honey_crown(struct honeycomb *h, struct honey_motion *m, int steps, int x, int y, uint32_t now)
{
	honey_rotate(h, m, clamp(steps, -20, 20) * 4, x, y, now);
}

int honey_target(const struct honeycomb *h, const struct honey_motion *m)
{
	struct honeycomb bounded = *h;

	if (m->pitch)
		return m->anchor;
	honey_bound(&bounded, 0);
	return h->count && !bounded.x && !bounded.y ? 0 : honey_nearest(&bounded);
}

int honey_focus(const struct honey_motion *m)
{
	return m->zooming && m->opens ? m->anchor : -1;
}

static void coast(int *pos, int *vel, int limit)
{
	int distance = *pos - limit * FP;
	int v = *vel;

	if (abs(distance) > FP / 2)
		v -= rounded(v * 7, 40) + rounded(distance, 400);
	else
		v -= rounded(v, 32);
	if (abs(v) < 4 && abs(distance) < FP) {
		*pos = limit * FP;
		*vel = 0;
		return;
	}
	if (abs(v) < 16 && abs(distance) <= FP / 2)
		v -= (v > 0) - (v < 0);
	*pos += v * TICK_MS;
	*vel = v;
}

static void zoom_step(struct honeycomb *h, struct honey_motion *m)
{
	if (m->tracking && m->last - m->moved >= m->quiet_ms) {
		m->tracking = false;
		gui_follow_aim(&m->zoom,
			       (m->opens ? HONEY_MAX_ZOOM : HONEY_NORMAL_ZOOM) * GUI_FOLLOW_ONE,
			       m->last);
	}
	/* In the motion's own time, which stands still while a turn is kept for later */
	m->zoom.last = m->last - TICK_MS;
	if (!gui_follow_step(&m->zoom, &s_pace, m->last) && !m->tracking)
		m->running = m->zooming = false;
	spacing(h, rounded(m->zoom.pos, GUI_FOLLOW_ONE));
	h->x = m->focus_x + rounded((m->origin_x - m->focus_x) * h->pitch, m->pitch);
	h->y = m->focus_y + rounded((m->origin_y - m->focus_y) * h->pitch, m->pitch);
	/* The icon goes to the middle as its page grows: a function of the zoom alone, so that it
	 * takes the same way back */
	if (m->anchor >= 0 && h->zoom > m->anchor_zoom) {
		int steps = HONEY_MAX_ZOOM - m->anchor_zoom;
		int left = HONEY_MAX_ZOOM - h->zoom;
		int x = -rounded(h->nodes[m->anchor].x * h->pitch, 256);
		int y = -rounded(h->nodes[m->anchor].y * h->pitch, 256);

		h->x = x + rounded((h->x - x) * left, steps);
		h->y = y + rounded((h->y - y) * left, steps);
	}
	honey_bound(h, 0);
	m->px -= rounded(m->px, 12);
	m->py -= rounded(m->py, 12);
	h->x += rounded(m->px, FP);
	h->y += rounded(m->py, FP);
	if (!m->running && h->zoom == HONEY_NORMAL_ZOOM)
		m->pitch = 0;
}

bool honey_tick(struct honeycomb *h, struct honey_motion *m, uint32_t now)
{
	uint32_t dt = now - m->last;

	if (!m->running)
		return false;
	if (dt > (m->zooming ? 1400u : 512u)) {
		if (m->zooming) {
			m->tracking = false;
			gui_follow_set(&m->zoom, (m->opens ? HONEY_MAX_ZOOM : HONEY_NORMAL_ZOOM) *
							 GUI_FOLLOW_ONE);
			zoom_step(h, m);
		}
		honey_bound(h, 0);
		m->running = false;
		return false;
	}
	/* Integrate at a fixed time step so callback jitter does not change the path. */
	while (dt >= TICK_MS && m->running) {
		dt -= TICK_MS;
		m->last += TICK_MS;
		if (m->zooming) {
			zoom_step(h, m);
			continue;
		}
		honey_bound(h, 0);
		coast(&m->px, &m->vx, h->x);
		coast(&m->py, &m->vy, h->y);
		m->running = m->vx || m->vy || abs(m->px - h->x * FP) >= FP ||
			     abs(m->py - h->y * FP) >= FP;
		h->x = rounded(m->px, FP);
		h->y = rounded(m->py, FP);
	}
	return m->running;
}
