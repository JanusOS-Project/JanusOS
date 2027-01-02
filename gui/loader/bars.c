// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The columns of a series (loader/bars.h), drawn by the object itself. It keeps where each one
 * stands, so that a new value has only the columns drawn again that stand otherwise.
 */
#include "loader/bars.h"

#include "bind/bind.h"
#include "gui/compositor.h"
#include "loader/shape.h"

#include "osal/log.h"

/* The least height of a column, over the round of its top, and that of a stub, in px */
#define LEAST 1
#define STUB  4
/* The line across: white, dashed, in px */
#define LINE	 2
#define DASH	 6
#define LINE_OPA (LV_OPA_COVER * 3 / 4)

/* As drawn: how far its foot is above the bottom, and how high it is, a stub's height negative */
struct column {
	int16_t foot, height;
};

struct bars {
	lv_obj_t *obj;
	/* The values, and where each column begins, or NULL: all at the bottom */
	const struct bind_series *series, *from;
	/* The value of a full column and that of the line, 0 for none; and whether the page names
	 * the first */
	int32_t most, mark;
	bool bounded;
	lv_color_t color, empty;
	/* An entry of 0 has a stub */
	bool stubs;
	int32_t gap;
	/* From the bottom, as drawn: the line's middle, -1 for none; and the columns */
	int32_t line;
	struct column columns[];
};

LOG_MODULE_DECLARE(gui, CONFIG_JANUS_GUI_LOG_LEVEL);

/* A column's sides, from the left edge of all: so wide are they all, as evenly as px allow */
static void sides(const struct bars *b, int32_t width, uint32_t i, int32_t *from, int32_t *wide)
{
	int32_t count = b->series->count;

	*from = (int32_t)i * (width + b->gap) / count;
	*wide = LV_MAX((width + b->gap) / count - b->gap, 1);
}

static int32_t radius_of(const struct bars *b, int32_t wide)
{
	return LV_MIN(lv_obj_get_style_radius(b->obj, LV_PART_MAIN), wide / 2);
}

/* The value of a full column: the page's, or the highest there is to show; 0 for nothing to show
 * in full, of which each entry is one of 0 */
static int32_t whole(const struct bars *b)
{
	int32_t most = b->mark;

	if (b->bounded)
		return LV_MAX(b->most, 0);
	for (uint32_t i = 0; i < b->series->count; i++)
		most = LV_MAX(most, b->series->values[i]);
	return most;
}

/* The px a part of the whole is high */
static int32_t rise(int32_t value, int32_t most, int32_t height)
{
	return (int32_t)(((int64_t)LV_MIN(value, most) * height + most / 2) / most);
}

/* Where a column stands that is wide px wide */
static struct column column_of(const struct bars *b, uint32_t i, int32_t most, int32_t wide,
			       int32_t height)
{
	int32_t round = radius_of(b, wide), low, high, tall;

	if (!b->series->values[i] || !most)
		return (struct column){ .height = (int16_t)(b->stubs ? -LV_MIN(STUB, height) : 0) };
	high = rise(b->series->values[i], most, height);
	if (!b->from)
		return (struct column){ .height = (int16_t)LV_CLAMP(LV_MIN(round + LEAST, height),
								    high, height) };
	/* Round at both ends, it is a dot at least, in the middle of what it stands for */
	low = LV_MIN(rise(b->from->values[i], most, height), high);
	tall = LV_MIN(LV_MAX(high - low, 2 * round + wide % 2), height);
	return (struct column){ .foot = (int16_t)LV_CLAMP(0, (low + high - tall) / 2,
							  height - tall),
				.height = (int16_t)tall };
}

/* Work out where all stands, and return what of it stands otherwise than before. The object's
 * place is not needed: from is the left and the bottom of what changed, to the right and the top */
static bool stand(struct bars *b, lv_point_t *from, lv_point_t *to)
{
	int32_t most = whole(b), width = lv_obj_get_content_width(b->obj);
	int32_t height = lv_obj_get_content_height(b->obj), line = -1, left, wide;

	*from = (lv_point_t){ .x = INT32_MAX, .y = INT32_MAX };
	*to = (lv_point_t){ .x = -1, .y = -1 };
	if (width <= 0 || height <= 0)
		return false;
	for (uint32_t i = 0; i < b->series->count; i++) {
		struct column now, was = b->columns[i];
		int32_t low;

		sides(b, width, i, &left, &wide);
		now = column_of(b, i, most, wide, height);
		if (now.foot == was.foot && now.height == was.height)
			continue;
		b->columns[i] = now;
		from->x = LV_MIN(from->x, left);
		to->x = LV_MAX(to->x, left + wide - 1);
		/* Of two columns on one foot only the round top of the lower one and what is above
		 * it differ */
		low = LV_MIN(now.foot, was.foot);
		if (now.foot == was.foot && now.height > 0 && was.height > 0)
			low += LV_MAX(LV_MIN(now.height, was.height) - radius_of(b, wide) - 1, 0);
		from->y = LV_MIN(from->y, low);
		to->y = LV_MAX(to->y, LV_MAX(now.foot + LV_ABS(now.height),
					     was.foot + LV_ABS(was.height)));
	}
	if (b->mark > 0 && b->mark <= most)
		line = LV_CLAMP(LINE / 2, rise(b->mark, most, height), height - LINE / 2);
	if (line != b->line) {
		from->x = 0;
		to->x = width - 1;
		from->y = LV_MIN(from->y,
				 LV_MIN(line < 0 ? b->line : line, b->line < 0 ? line : b->line) -
					 LINE);
		to->y = LV_MAX(to->y, LV_MAX(line, b->line) + LINE);
		b->line = line;
	}
	return to->x >= 0;
}

/* Have what stands otherwise drawn again. Whoever has the values has told of the change of the
 * object (bind_changes()) */
static void changed(struct bars *b)
{
	lv_point_t from, to;
	lv_area_t box, area;

	if (!stand(b, &from, &to))
		return;
	lv_obj_get_content_coords(b->obj, &box);
	area = (lv_area_t){ .x1 = box.x1 + from.x,
			    .y1 = box.y2 + 1 - to.y,
			    .x2 = box.x1 + to.x,
			    .y2 = box.y2 - LV_MAX(from.y, 0) };
	lv_obj_invalidate_area(b->obj, &area);
}

static void draw_columns(const struct bars *b, lv_layer_t *layer, const lv_area_t *box)
{
	int32_t left, wide;
	lv_draw_fill_dsc_t d;
	lv_area_t column;

	lv_draw_fill_dsc_init(&d);
	d.opa = layer->opa;
	for (uint32_t i = 0; i < b->series->count; i++) {
		int32_t height = b->columns[i].height;
		bool stub = height < 0;

		if (!height)
			continue;
		sides(b, lv_area_get_width(box), i, &left, &wide);
		column.x1 = box->x1 + left;
		column.x2 = column.x1 + wide - 1;
		column.y2 = box->y2 - b->columns[i].foot;
		column.y1 = column.y2 + 1 - LV_ABS(height);
		d.color = shape_color(layer, stub ? b->empty : b->color);
		d.radius = LV_MIN(radius_of(b, wide), stub ? STUB / 2 : LV_COORD_MAX);
		/* It goes on below the bottom, which has cut off all that is there: the foot is
		 * straight */
		if (!stub && !b->from)
			column.y2 += d.radius;
		lv_draw_fill(layer, &d, &column);
	}
}

static void draw(const struct bars *b, lv_layer_t *layer)
{
	lv_draw_line_dsc_t d;
	lv_area_t box, was;

	lv_obj_get_content_coords(b->obj, &box);
	if (!gui_paint_narrow(layer, &box, &was))
		return;
	draw_columns(b, layer, &box);
	if (b->line >= 0) {
		lv_draw_line_dsc_init(&d);
		d.color = shape_color(layer, lv_color_white());
		d.opa = (lv_opa_t)(LINE_OPA * layer->opa / LV_OPA_COVER);
		d.width = LINE;
		d.dash_width = d.dash_gap = DASH;
		d.p1.x = box.x1;
		d.p2.x = box.x2;
		d.p1.y = d.p2.y = box.y2 + 1 - b->line;
		lv_draw_line(layer, &d);
	}
	gui_paint_widen(layer, &was);
}

static void event(lv_event_t *e)
{
	struct bars *b = lv_event_get_user_data(e);
	lv_point_t from, to;

	switch (lv_event_get_code(e)) {
	case LV_EVENT_DRAW_MAIN:
		draw(b, lv_event_get_layer(e));
		break;
	case LV_EVENT_SIZE_CHANGED:
	case LV_EVENT_STYLE_CHANGED:
		/* LVGL has all of the object drawn again */
		(void)stand(b, &from, &to);
		break;
	case LV_EVENT_DELETE:
		lv_free(b);
		break;
	default:
		break;
	}
}

static void series_changed(lv_observer_t *observer, lv_subject_t *subject)
{
	(void)subject;
	changed(lv_observer_get_user_data(observer));
}

static void most_changed(lv_observer_t *observer, lv_subject_t *subject)
{
	struct bars *b = lv_observer_get_user_data(observer);

	b->most = lv_subject_get_int(subject);
	changed(b);
}

static void mark_changed(lv_observer_t *observer, lv_subject_t *subject)
{
	struct bars *b = lv_observer_get_user_data(observer);

	b->mark = LV_MAX(lv_subject_get_int(subject), 0);
	changed(b);
}

lv_obj_t *bars_create(lv_obj_t *parent)
{
	lv_obj_t *obj = lv_obj_create(parent);

	if (obj)
		shape_reset(obj);
	return obj;
}

bool bars_attach(const struct page_plan *plan, const struct ui_node *node, lv_obj_t *obj)
{
	const struct ui_field *max = ui_field(node, UI_MAX), *mark = ui_field(node, UI_MARK);
	const struct ui_field *gap = ui_field(node, UI_GAP);
	const struct ui_field *color = ui_field(node, UI_FILL_COLOR);
	const struct ui_field *empty = ui_field(node, UI_EMPTY_COLOR);
	lv_subject_t *series = plan_bound(plan, node, UI_BIND, PLAN_SERIES);
	lv_subject_t *most = plan_bound(plan, node, UI_MAX_BIND, PLAN_NUMBER);
	lv_subject_t *line = plan_bound(plan, node, UI_MARK_BIND, PLAN_NUMBER);
	lv_subject_t *from = plan_bound(plan, node, UI_FROM_BIND, PLAN_SERIES);
	const struct bind_series *values, *feet;
	struct bars *b;

	if (!series || (ui_field(node, UI_MAX_BIND) && !most) ||
	    (ui_field(node, UI_MARK_BIND) && !line) || (ui_field(node, UI_FROM_BIND) && !from))
		return false;
	values = bind_series(series);
	feet = from ? bind_series(from) : NULL;
	if (feet && feet->count != values->count) {
		LOG_ERR("%s line %u: %s: %u values, not %u", plan_name(plan), node->line,
			ui_text(node, UI_FROM_BIND), (unsigned)feet->count,
			(unsigned)values->count);
		return false;
	}
	b = lv_malloc_zeroed(sizeof(*b) + values->count * sizeof(b->columns[0]));
	if (!b)
		return false;
	b->obj = obj;
	b->series = values;
	b->from = feet;
	b->bounded = max || most;
	b->most = max ? max->number : 0;
	b->mark = mark ? mark->number : 0;
	b->color = color ? lv_color_hex((uint32_t)color->number) : lv_color_white();
	b->empty = lv_color_hex(empty ? (uint32_t)empty->number : 0);
	b->stubs = empty;
	b->gap = gap ? LV_MAX(gap->number, 0) : 0;
	b->line = -1;
	/* The first to be told of the deletion, by which it goes */
	if (!lv_obj_add_event_cb(obj, event, LV_EVENT_ALL, b)) {
		lv_free(b);
		return false;
	}
	return (!most || lv_subject_add_observer_obj(most, most_changed, obj, b)) &&
	       (!line || lv_subject_add_observer_obj(line, mark_changed, obj, b)) &&
	       (!from || lv_subject_add_observer_obj(from, series_changed, obj, b)) &&
	       lv_subject_add_observer_obj(series, series_changed, obj, b);
}
