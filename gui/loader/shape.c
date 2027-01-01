// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The drawing of a part of a whole (loader/shape.h). LVGL's own arc and bar have an object's part
 * for each piece, and draw all of themselves again for a change of one px.
 */
#include "loader/shape.h"

#include "gui/compositor.h"
#include "gui/still.h"

/* The line of a ring that names none, in px */
#define THICKNESS 8
#define TURN	  360
#define HALF	  (TURN / 2)
/* LVGL's angles begin at the right */
#define TOP 270

void shape_reset(lv_obj_t *obj)
{
	static lv_style_t round;
	static bool made;

	if (!made) {
		made = true;
		lv_style_init(&round);
		lv_style_set_radius(&round, LV_RADIUS_CIRCLE);
	}
	lv_obj_remove_style_all(obj);
	lv_obj_add_style(obj, &round, 0);
	lv_obj_set_size(obj, lv_pct(100), lv_pct(100));
	lv_obj_set_scrollable(obj, false);
}

void shape_init(struct shape *s, lv_obj_t *obj, const struct ui_node *node)
{
	const struct ui_field *kind = ui_field(node, UI_GAUGE_KIND);
	const struct ui_field *direction = ui_field(node, UI_DIRECTION);
	const struct ui_field *thickness = ui_field(node, UI_THICKNESS);
	const struct ui_field *color = ui_field(node, UI_FILL_COLOR);
	const struct ui_field *track = ui_field(node, UI_TRACK_COLOR);

	*s = (struct shape){
		.obj = obj,
		.ring = kind && kind->number,
		.up = direction && direction->number,
		.thickness = thickness ? thickness->number : THICKNESS,
		.color = color ? lv_color_hex((uint32_t)color->number) : lv_color_white(),
		.track = lv_color_hex(track ? (uint32_t)track->number : 0),
		.tracked = track,
	};
}

int32_t shape_part(int32_t value, int32_t min, int32_t max)
{
	int64_t span = (int64_t)max - min, from = (int64_t)value - min;

	if (span <= 0 || from <= 0)
		return 0;
	/* Whole only at the maximum, and something for whatever is above the minimum */
	if (from >= span)
		return SHAPE_WHOLE;
	return (int32_t)LV_CLAMP(1, (from * SHAPE_WHOLE + span / 2) / span, SHAPE_WHOLE - 1);
}

lv_color_t shape_color(const lv_layer_t *layer, lv_color_t color)
{
	lv_color32_t over = layer->recolor;

	return over.alpha ? lv_color_mix(lv_color_make(over.red, over.green, over.blue), color,
					 over.alpha) :
			    color;
}

static int32_t length(const struct shape *s, const lv_area_t *box)
{
	return s->up ? lv_area_get_height(box) : lv_area_get_width(box);
}

int32_t shape_length(const struct shape *s)
{
	lv_area_t box;

	lv_obj_get_content_coords(s->obj, &box);
	return LV_MAX(length(s, &box), 1);
}

/* A part of so many steps, degrees or px, the nearest: all of them only for the whole, one for the
 * least */
static int32_t steps(int32_t part, int32_t all)
{
	if (part <= 0 || all <= 0)
		return 0;
	if (part >= SHAPE_WHOLE)
		return all;
	return LV_CLAMP(1, (int32_t)(((int64_t)part * all + SHAPE_WHOLE / 2) / SHAPE_WHOLE),
			LV_MAX(all - 1, 1));
}

static int32_t whole(const struct shape *s)
{
	return s->ring ? TURN : shape_length(s);
}

static int32_t extent(const struct shape *s, int32_t part)
{
	return steps(part, whole(s));
}

/* Where it is on its way: at an end from less than a step on. The one step that stays next to an
 * end is for a value that rests there; here it would stay alone until the motion is at rest */
static int32_t passing(const struct shape *s, int32_t part, int32_t to)
{
	int64_t left = to > part ? to - part : part - to;

	return (to <= 0 || to >= SHAPE_WHOLE) && left * whole(s) < SHAPE_WHOLE ? to : part;
}

/* ------------------------------------------------------------------ a ring */

/* Its middle, and its radius to the outer edge of the line */
static lv_point_t middle(const struct shape *s, int32_t *radius)
{
	lv_area_t box;

	lv_obj_get_content_coords(s->obj, &box);
	*radius = LV_MIN(lv_area_get_width(&box), lv_area_get_height(&box)) / 2;
	return (lv_point_t){ .x = box.x1 + lv_area_get_width(&box) / 2,
			     .y = box.y1 + lv_area_get_height(&box) / 2 };
}

static void draw_arc(lv_layer_t *layer, lv_draw_arc_dsc_t *d, lv_color_t color, int32_t from,
		     int32_t to)
{
	d->color = shape_color(layer, color);
	d->start_angle = TOP + from;
	d->end_angle = TOP + to;
	/* A whole one has no ends */
	d->rounded = to - from < TURN;
	lv_draw_arc(layer, d);
}

/*
 * An empty or a full one is one ring. Of any other each half is drawn apart: LVGL draws a whole
 * ring faster than an arc, and a half that is filled needs no track below it. A large ring that
 * moves with its page is drawn again with each frame.
 */
static void draw_ring(const struct shape *s, lv_layer_t *layer)
{
	int32_t end = extent(s, s->shown), radius;
	lv_draw_arc_dsc_t d;
	lv_area_t half, was;

	lv_draw_arc_dsc_init(&d);
	d.center = middle(s, &radius);
	if (radius <= 0)
		return;
	d.radius = (uint16_t)radius;
	d.width = LV_MIN(s->thickness, radius);
	d.opa = layer->opa;
	if (end == 0 || end == TURN) {
		if (end || s->tracked)
			draw_arc(layer, &d, end ? s->color : s->track, 0, TURN);
		return;
	}
	for (int32_t from = 0; from < TURN; from += HALF) {
		lv_obj_get_coords(s->obj, &half);
		if (from)
			half.x2 = d.center.x - 1;
		else
			half.x1 = d.center.x;
		if (!gui_paint_narrow(layer, &half, &was))
			continue;
		if (end >= from + HALF) {
			draw_arc(layer, &d, s->color, 0, TURN);
		} else {
			if (s->tracked)
				draw_arc(layer, &d, s->track, 0, TURN);
			if (end > from)
				draw_arc(layer, &d, s->color, from, end);
			/* The round ends of the right half's go on in the left one */
			if (from)
				draw_arc(layer, &d, s->color, 0, 1);
			if (from && end <= from)
				draw_arc(layer, &d, s->color, end - 1, end);
		}
		gui_paint_widen(layer, &was);
	}
}

/* What is drawn otherwise once the arc ends elsewhere, with its round ends */
static lv_area_t ring_change(const struct shape *s, int32_t from, int32_t to)
{
	lv_area_t area;
	lv_point_t at;
	int32_t radius;

	at = middle(s, &radius);
	/* A half that is filled now, or not any more: its soft edges have something else behind */
	if (from / HALF != to / HALF)
		return (lv_area_t){ .x1 = at.x - radius,
				    .y1 = at.y - radius,
				    .x2 = at.x + radius,
				    .y2 = at.y + radius };
	/* From nothing the end at the top comes, too */
	lv_draw_arc_get_area(at.x, at.y, (uint16_t)LV_MAX(radius, 0), TOP + from, TOP + to,
			     LV_MIN(s->thickness, radius), true, &area);
	return area;
}

/* ------------------------------------------------------------------ a bar */

static int32_t radius_of(const struct shape *s, const lv_area_t *box)
{
	int32_t least = LV_MIN(lv_area_get_width(box), lv_area_get_height(box));

	return LV_MIN(lv_obj_get_style_radius(s->obj, LV_PART_MAIN), least / 2);
}

/* The filled end of a capsule is round, too; that of a bar with corners is straight */
static bool round_end(const struct shape *s, const lv_area_t *box, int32_t radius)
{
	int32_t thick = s->up ? lv_area_get_width(box) : lv_area_get_height(box);

	return radius >= thick / 2;
}

/* The first so many px of the bar */
static lv_area_t first(const struct shape *s, const lv_area_t *box, int32_t px)
{
	lv_area_t area = *box;

	if (s->up)
		area.y1 = area.y2 - px + 1;
	else
		area.x2 = area.x1 + px - 1;
	return area;
}

static void draw_bar(const struct shape *s, lv_layer_t *layer)
{
	int32_t px = extent(s, s->shown), thick, radius, less;
	lv_draw_fill_dsc_t d;
	lv_area_t box, filled, was;

	lv_obj_get_content_coords(s->obj, &box);
	thick = s->up ? lv_area_get_width(&box) : lv_area_get_height(&box);
	if (thick <= 0 || length(s, &box) <= 0)
		return;
	radius = radius_of(s, &box);
	lv_draw_fill_dsc_init(&d);
	d.opa = layer->opa;
	d.radius = radius;
	if (s->tracked) {
		d.color = shape_color(layer, s->track);
		lv_draw_fill(layer, &d, &box);
	}
	if (px == 0)
		return;
	d.color = shape_color(layer, s->color);
	filled = first(s, &box, px);
	if (!round_end(s, &box, radius)) {
		/* The bar itself, cut off */
		if (gui_paint_narrow(layer, &filled, &was)) {
			lv_draw_fill(layer, &d, &box);
			gui_paint_widen(layer, &was);
		}
		return;
	}
	/* Less than its two ends is a dot that grows, within the round end of the bar */
	less = (thick - px) / 2;
	if (less > 0 && s->up) {
		filled.x1 += less;
		filled.x2 -= less;
	} else if (less > 0) {
		filled.y1 += less;
		filled.y2 -= less;
	}
	lv_draw_fill(layer, &d, &filled);
}

static lv_area_t bar_change(const struct shape *s, int32_t from, int32_t to)
{
	int32_t radius;
	lv_area_t box, area;

	lv_obj_get_content_coords(s->obj, &box);
	area = first(s, &box, to);
	radius = radius_of(s, &box);
	/* A round end changes as far back as it is round; less than two of them all of it */
	if (round_end(s, &box, radius))
		from = from < 2 * radius + 2 ? 0 : from - radius - 1;
	if (s->up)
		area.y2 = box.y2 - from;
	else
		area.x1 = box.x1 + from;
	return area;
}

/* ------------------------------------------------------------------ either */

void shape_show(struct shape *s, int32_t part, int32_t to)
{
	int32_t was, now;
	lv_area_t area;

	part = LV_CLAMP(0, passing(s, part, to), SHAPE_WHOLE);
	was = extent(s, s->shown);
	now = extent(s, part);
	if (was == now) {
		s->shown = part;
		return;
	}
	gui_still_changed(s->obj);
	s->shown = part;
	area = s->ring ? ring_change(s, LV_MIN(was, now), LV_MAX(was, now)) :
			 bar_change(s, LV_MIN(was, now), LV_MAX(was, now));
	lv_obj_invalidate_area(s->obj, &area);
}

void shape_draw(const struct shape *s, lv_layer_t *layer)
{
	if (s->ring)
		draw_ring(s, layer);
	else
		draw_bar(s, layer);
}
