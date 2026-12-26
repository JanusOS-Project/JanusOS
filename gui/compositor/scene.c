// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Compose live planes and cached views within the damaged area.
 */
#include "compositor/sample.h"
#include "trace/ui.h"
#include "src/misc/lv_area_private.h"

static bool valid(const lv_area_t *a)
{
	return a->x2 >= a->x1 && a->y2 >= a->y1;
}

static lv_area_t extent(const struct gui_transform *t)
{
	lv_area_t a = t->bounds;
	if (t->angle) {
		/* A conservative envelope for scaled images rotated around their centre. */
		int32_t w = lv_area_get_width(&a), h = lv_area_get_height(&a);
		a.x1 -= h / 2 + 2;
		a.x2 += h / 2 + 2;
		a.y1 -= w / 2 + 2;
		a.y2 += w / 2 + 2;
	}
	return a;
}

void gui_scene_damage(struct gui_scene *s, const lv_area_t *area)
{
	if (!valid(area))
		return;
	if (s->damaged)
		lv_area_join(&s->dirty, &s->dirty, area);
	else
		s->dirty = *area;
	s->damaged = true;
}

static void dirty(struct gui_scene *s, const struct gui_plane *p)
{
	lv_area_t a = extent(&p->transform);
	if (p->transform.opacity && (p->paint || p->surface))
		gui_scene_damage(s, &a);
}

bool gui_scene_invalidate(struct gui_scene *s, lv_obj_t *host)
{
	if (!s->damaged || !host)
		return false;
	lv_obj_invalidate_area(host, &s->dirty);
	s->damaged = false;
	return true;
}

static void replace(struct gui_scene *s, unsigned i, gui_surface_t id, gui_paint_fn paint,
		    void *user)
{
	struct gui_plane *p = &s->planes[i];
	dirty(s, p);
	gui_surface_put(p->surface);
	p->surface = id;
	p->paint = paint;
	p->tiles = NULL;
	p->user = user;
	dirty(s, p);
}

bool gui_scene_snapshot(struct gui_scene *s, unsigned i, gui_surface_t id)
{
	if (i >= GUI_SCENE_PLANES || !gui_surface_hold(id))
		return false;
	replace(s, i, id, NULL, NULL);
	return true;
}

bool gui_scene_live(struct gui_scene *s, unsigned i, gui_paint_fn paint, void *user)
{
	if (i >= GUI_SCENE_PLANES || !paint)
		return false;
	replace(s, i, 0, paint, user);
	return true;
}

bool gui_scene_move(struct gui_scene *s, unsigned i, const struct gui_transform *to)
{
	struct gui_plane *p;
	if (i >= GUI_SCENE_PLANES || !to || !valid(&to->bounds) || to->radius < 0 ||
	    (to->circular && !to->radius) || (to->radius && to->angle))
		return false;
	p = &s->planes[i];
	if (lv_area_is_equal(&to->bounds, &p->transform.bounds) &&
	    to->circular == p->transform.circular && to->angle == p->transform.angle &&
	    to->radius == p->transform.radius && to->opacity == p->transform.opacity)
		return true;
	dirty(s, p);
	p->transform = *to;
	dirty(s, p);
	return true;
}

bool gui_scene_thaw(struct gui_scene *s, unsigned i, gui_paint_fn paint, void *user)
{
	struct gui_plane *p;

	if (i >= GUI_SCENE_PLANES || !paint)
		return false;
	p = &s->planes[i];
	gui_surface_put(p->surface);
	p->surface = 0;
	p->paint = paint;
	p->tiles = NULL;
	p->user = user;
	return true;
}

bool gui_scene_tiles(struct gui_scene *s, unsigned i, gui_tiles_fn tiles)
{
	if (i >= GUI_SCENE_PLANES || !s->planes[i].paint)
		return false;
	s->planes[i].tiles = tiles;
	return true;
}

void gui_scene_remove(struct gui_scene *s, unsigned i)
{
	if (i >= GUI_SCENE_PLANES)
		return;
	replace(s, i, 0, NULL, NULL);
	s->planes[i] = (struct gui_plane){ 0 };
}

void gui_scene_clear(struct gui_scene *s)
{
	for (unsigned i = 0; i < GUI_SCENE_PLANES; i++)
		gui_scene_remove(s, i);
}

bool gui_transform_covers(const struct gui_transform *t, const lv_area_t *a)
{
	int64_t x, y, dx, dy;
	if (t->angle || t->opacity != LV_OPA_COVER)
		return false;
	if (!t->circular)
		return lv_area_is_in(a, &t->bounds, t->radius);
	if (!lv_area_is_in(a, &t->bounds, 0))
		return false;
	/* Twice the farthest corner distance, including the pixel edges. */
	x = (int64_t)t->bounds.x1 + t->bounds.x2 + 1;
	y = (int64_t)t->bounds.y1 + t->bounds.y2 + 1;
	dx = LV_MAX(x - 2LL * a->x1, 2LL * (a->x2 + 1LL) - x);
	dy = LV_MAX(y - 2LL * a->y1, 2LL * (a->y2 + 1LL) - y);
	return dx <= 65535 && dy <= 65535 && dx * dx + dy * dy <= 4LL * t->radius * t->radius;
}

bool gui_paint_clip(const lv_layer_t *layer, lv_area_t *area)
{
	return lv_area_intersect(area, area, &layer->_clip_area);
}

bool gui_paint_narrow(lv_layer_t *layer, const lv_area_t *area, lv_area_t *was)
{
	lv_area_t both;

	*was = layer->_clip_area;
	if (!lv_area_intersect(&both, was, area))
		return false;
	layer->_clip_area = both;
	return true;
}

void gui_paint_widen(lv_layer_t *layer, const lv_area_t *was)
{
	layer->_clip_area = *was;
}

static bool opaque(const struct gui_plane *p)
{
	const lv_draw_buf_t *b = gui_surface_image(p->surface);

	return b && b->header.cf == LV_COLOR_FORMAT_RGB565 && !p->transform.angle &&
	       p->transform.opacity == LV_OPA_COVER;
}

/* Whether a picture from plane i on hides the whole area */
static bool covered(const struct gui_scene *s, unsigned i, const lv_area_t *a)
{
	for (; i < GUI_SCENE_PLANES; i++)
		if (opaque(&s->planes[i]) && gui_transform_covers(&s->planes[i].transform, a))
			return true;
	return false;
}

void gui_scene_backdrop(const struct gui_scene *s, lv_layer_t *layer, lv_color_t color)
{
	lv_area_t rest[4] = { layer->_clip_area };
	lv_draw_fill_dsc_t fill;
	int count = 1;

	if (covered(s, 0, &layer->_clip_area))
		return;
	for (unsigned i = 0; i < GUI_SCENE_PLANES; i++) {
		const struct gui_transform *t = &s->planes[i].transform;

		if (!opaque(&s->planes[i]) || t->radius)
			continue;
		count = lv_area_diff(rest, &layer->_clip_area, &t->bounds);
		if (count >= 0)
			break;
		count = 1;
		rest[0] = layer->_clip_area;
	}
	lv_draw_fill_dsc_init(&fill);
	fill.color = color;
	for (int i = 0; i < count; i++)
		lv_draw_fill(layer, &fill, &rest[i]);
}

/* Whether any of plane i is to be painted within the clip, and what */
static bool shown(const struct gui_scene *s, unsigned i, const lv_area_t *clip, lv_area_t *out)
{
	const struct gui_plane *p = &s->planes[i];

	if (!p->transform.opacity || (!p->surface && !p->paint))
		return false;
	*out = extent(&p->transform);
	return lv_area_intersect(out, out, clip) && !covered(s, i + 1, out);
}

void gui_scene_draw(const struct gui_scene *s, lv_layer_t *layer)
{
	uint32_t stamp = ui_trace_begin(), pixels = 0;
	lv_area_t clip = layer->_clip_area;
	for (unsigned i = 0; i < GUI_SCENE_PLANES; i++) {
		const struct gui_plane *p = &s->planes[i];
		lv_area_t a;
		if (!shown(s, i, &clip, &a))
			continue;
		pixels += lv_area_get_size(&a);
		layer->_clip_area = a;
		if (p->paint)
			p->paint(layer, &p->transform, p->user);
		else
			gui_snapshot_draw(layer, gui_surface_image(p->surface), &p->transform);
		layer->_clip_area = clip;
	}
	ui_trace_end(UI_COMPOSE, stamp, pixels);
}

/* The pictures the scene consists of within the clip; false if it has anything else */
static bool list(const struct gui_scene *s, const lv_area_t *clip, struct mosaic *m)
{
	for (unsigned i = 0; i < GUI_SCENE_PLANES; i++) {
		const struct gui_plane *p = &s->planes[i];
		struct mosaic_run *run = &m->runs[m->run_count];
		struct gui_tile *out = &m->tiles[m->tile_count];
		unsigned room = GUI_SCENE_TILES - m->tile_count;
		int count = -1;

		if (!shown(s, i, clip, &run->clip))
			continue;
		if (p->tiles) {
			count = p->tiles(out, room, &run->clip, &p->transform, p->user);
		} else if (p->surface && room) {
			*out = (struct gui_tile){ gui_surface_image(p->surface), p->transform };
			count = 1;
		}
		if (count < 0)
			return false;
		for (int j = 0; j < count; j++)
			if (!sample_able(&out[j]))
				return false;
		run->count = count;
		m->tile_count += count;
		m->run_count++;
	}
	return true;
}

/* A plain ground, or one picture as it is on it: a fill and a copy, which LVGL's draw units have
 * faster ways for */
static bool simple(const struct mosaic *m)
{
	const struct gui_transform *t = &m->tiles[0].to;
	const lv_draw_buf_t *src = m->tiles[0].src;

	return !m->tile_count || (m->tile_count == 1 && !t->radius && t->opacity == LV_OPA_COVER &&
				  lv_area_get_width(&t->bounds) == src->header.w &&
				  lv_area_get_height(&t->bounds) == src->header.h);
}

void gui_scene_compose(const struct gui_scene *s, lv_layer_t *layer, lv_color_t ground)
{
	struct mosaic *m = mosaic_begin(layer);
	uint32_t stamp = ui_trace_begin();

	if (m && list(s, &layer->_clip_area, m) && !simple(m)) {
		m->ground = ground;
		m->covered = covered(s, 0, &layer->_clip_area);
		mosaic_draw(layer);
		ui_trace_end(UI_COMPOSE, stamp, lv_area_get_size(&layer->_clip_area));
		return;
	}
	gui_scene_backdrop(s, layer, ground);
	gui_scene_draw(s, layer);
}
