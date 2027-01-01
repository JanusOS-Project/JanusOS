// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The nearest target for a press beside it, see gui/target.h. Two looks through the tree: for that
 * target, and for something to see that is nearer to the finger and none.
 *
 * The press is moved, not the targets made larger (lv_obj_set_ext_click_area()): two larger ones
 * would overlap, and LVGL gives the overlap to the one drawn last, also where the finger is on the
 * other. Nor does LVGL look for a widget outside its parent.
 */
#include "gui/target.h"
#include "gesture/target.h"

/* Of the bits LVGL keeps for a widget's owner */
#define TARGET	 0
#define GROUND	 1
#define FOLLOW_H 2
#define FOLLOW_V 3

#define REACH CONFIG_JANUS_TARGET_REACH_PX

/* A search from a point on */
struct search {
	lv_display_t *disp;
	lv_point_t from;
	/* The best so far, its distance squared, -1 for none, and what shows of it */
	lv_point_t to;
	int32_t away;
	lv_area_t target;
	/* Something that is no target has the press */
	bool kept;
};

void gui_target_set(lv_obj_t *obj, bool takes)
{
	lv_obj_set_user_flag(obj, TARGET, takes);
	lv_obj_set_user_flag(obj, GROUND, !takes);
}

bool gui_target_is(const lv_obj_t *obj)
{
	return lv_obj_get_user_flag((lv_obj_t *)obj, TARGET);
}

void gui_target_follows(lv_obj_t *obj, lv_dir_t way)
{
	lv_obj_set_user_flag(obj, FOLLOW_H, way & LV_DIR_HOR);
	lv_obj_set_user_flag(obj, FOLLOW_V, way & LV_DIR_VER);
}

bool target_follows(lv_obj_t *obj, lv_dir_t way)
{
	return ((way & LV_DIR_HOR) && lv_obj_get_user_flag(obj, FOLLOW_H)) ||
	       ((way & LV_DIR_VER) && lv_obj_get_user_flag(obj, FOLLOW_V));
}

lv_obj_t *target_at(lv_display_t *disp, lv_point_t at)
{
	lv_obj_t *const layers[] = { lv_display_get_layer_sys(disp), lv_display_get_layer_top(disp),
				     lv_display_get_screen_active(disp),
				     lv_display_get_layer_bottom(disp) };
	lv_obj_t *obj = NULL;

	for (size_t i = 0; obj == NULL && i < sizeof(layers) / sizeof(layers[0]); i++)
		obj = lv_indev_search_obj(layers[i], &at);
	return obj;
}

static bool as_large(const lv_obj_t *obj, lv_display_t *disp)
{
	return lv_obj_get_width(obj) >= lv_display_get_horizontal_resolution(disp) &&
	       lv_obj_get_height(obj) >= lv_display_get_vertical_resolution(disp);
}

/* A target a finger can miss that shows, and what of it does */
static bool shows(lv_obj_t *obj, lv_display_t *disp, lv_area_t *shown)
{
	if (!gui_target_is(obj) || !lv_obj_is_clickable(obj) ||
	    lv_obj_has_state(obj, LV_STATE_DISABLED) || as_large(obj, disp))
		return false;
	lv_obj_get_coords(obj, shown);
	return lv_obj_area_is_visible(obj, shown);
}

/* The point of an area that is nearest to another, and how far away that is, squared */
static int32_t nearest(const lv_area_t *area, lv_point_t from, lv_point_t *to)
{
	int32_t dx, dy;

	to->x = LV_CLAMP(area->x1, from.x, area->x2);
	to->y = LV_CLAMP(area->y1, from.y, area->y2);
	dx = to->x - from.x;
	dy = to->y - from.y;
	return dx * dx + dy * dy;
}

static bool in_reach(lv_point_t from, lv_point_t to)
{
	return LV_ABS(to.x - from.x) <= REACH && LV_ABS(to.y - from.y) <= REACH;
}

static lv_obj_tree_walk_res_t look(lv_obj_t *obj, void *user)
{
	struct search *s = user;
	lv_area_t shown;
	lv_point_t to;
	int32_t away;

	if (lv_obj_is_hidden(obj))
		return LV_OBJ_TREE_WALK_SKIP_CHILDREN;
	if (!shows(obj, s->disp, &shown))
		return LV_OBJ_TREE_WALK_NEXT;
	away = nearest(&shown, s->from, &to);
	if (!in_reach(s->from, to) || (s->away >= 0 && away >= s->away))
		return LV_OBJ_TREE_WALK_NEXT;
	/* Not one that something else lies over there */
	if (target_at(s->disp, to) != obj)
		return LV_OBJ_TREE_WALK_NEXT;
	s->to = to;
	s->away = away;
	s->target = shown;
	return LV_OBJ_TREE_WALK_NEXT;
}

/* Where a label has its text: without the room beside it. False if there is none */
static bool text_area(const lv_obj_t *label, lv_area_t *area)
{
	int32_t width = lv_obj_get_self_width(label);
	int32_t room;
	lv_text_align_t align;

	lv_obj_get_content_coords(label, area);
	room = lv_area_get_width(area) - width;
	if (width <= 0 || room <= 0)
		return width > 0;
	align = lv_obj_calculate_style_text_align(label, LV_PART_MAIN, lv_label_get_text(label));
	if (align == LV_TEXT_ALIGN_CENTER)
		area->x1 += room / 2;
	else if (align == LV_TEXT_ALIGN_RIGHT)
		area->x1 += room;
	lv_area_set_width(area, width);
	return true;
}

/* Whether there is something of an object's own to see, and where: a box with a ground or an edge,
 * a text, or what else a widget draws */
static bool seen(const lv_obj_t *obj, lv_area_t *shown)
{
	bool box = lv_obj_get_style_bg_opa(obj, LV_PART_MAIN) > LV_OPA_MIN ||
		   (lv_obj_get_style_border_width(obj, LV_PART_MAIN) > 0 &&
		    lv_obj_get_style_border_opa(obj, LV_PART_MAIN) > LV_OPA_MIN);

	lv_obj_get_coords(obj, shown);
	if (!box && (lv_obj_check_type(obj, &lv_obj_class) ||
		     (lv_obj_check_type(obj, &lv_label_class) && !text_area(obj, shown))))
		return false;
	return lv_obj_get_style_opa_recursive(obj, LV_PART_MAIN) > LV_OPA_MIN &&
	       lv_obj_area_is_visible(obj, shown);
}

/* Whether what shows is part of the target or lies under it, and so keeps no press from it: its
 * ground, or a sign so close beside or below it that its middle is in reach. A text above a target
 * is a heading, however close */
static bool of_target(const lv_obj_t *obj, const lv_area_t *shown, const lv_area_t *target)
{
	const lv_point_t middle = { (shown->x1 + shown->x2) / 2, (shown->y1 + shown->y2) / 2 };
	lv_point_t to;

	if (shown->x1 <= target->x1 && shown->y1 <= target->y1 && shown->x2 >= target->x2 &&
	    shown->y2 >= target->y2)
		return true;
	if (lv_obj_check_type(obj, &lv_label_class) && shown->y2 < target->y1)
		return false;
	nearest(target, middle, &to);
	return in_reach(middle, to);
}

/* Whether an object lies on another, or is it */
static bool lies_on(const lv_obj_t *obj, const lv_obj_t *on)
{
	while (obj != NULL && obj != on)
		obj = lv_obj_get_parent(obj);
	return obj != NULL;
}

/* What is no target and nearer than the one found has the press */
static lv_obj_tree_walk_res_t keep(lv_obj_t *obj, void *user)
{
	struct search *s = user;
	lv_area_t shown;
	lv_point_t to;

	/* What is in a target is the target's */
	if (lv_obj_is_hidden(obj) || shows(obj, s->disp, &shown))
		return LV_OBJ_TREE_WALK_SKIP_CHILDREN;
	lv_obj_get_coords(obj, &shown);
	if (nearest(&shown, s->from, &to) >= s->away || !seen(obj, &shown) ||
	    nearest(&shown, s->from, &to) >= s->away || of_target(obj, &shown, &s->target))
		return LV_OBJ_TREE_WALK_NEXT;
	/* It is not there to see if what LVGL finds there is not what it lies on */
	if (!lies_on(obj, target_at(s->disp, to)))
		return LV_OBJ_TREE_WALK_NEXT;
	s->kept = true;
	return LV_OBJ_TREE_WALK_END;
}

lv_point_t target_for(lv_display_t *disp, lv_point_t at)
{
	struct search s = { .disp = disp, .from = at, .to = at, .away = -1 };
	lv_obj_t *obj = target_at(disp, at);

	if (obj == NULL ||
	    !(lv_obj_get_user_flag(obj, GROUND) || (gui_target_is(obj) && as_large(obj, disp))))
		return at;
	lv_obj_tree_walk(lv_obj_get_screen(obj), look, &s);
	if (s.away >= 0)
		lv_obj_tree_walk(lv_obj_get_screen(obj), keep, &s);
	return s.kept ? at : s.to;
}

struct tour {
	lv_display_t *disp;
	void (*each)(const struct gui_target *t, void *user);
	void *user;
};

/* How far a press that starts from a point on a target gets it one way: the points of a line */
static int32_t reach(const struct tour *tour, const lv_obj_t *obj, lv_point_t at, int32_t dx,
		     int32_t dy)
{
	int32_t w = lv_display_get_horizontal_resolution(tour->disp);
	int32_t h = lv_display_get_vertical_resolution(tour->disp);
	int32_t n = 0;

	for (at.x += dx, at.y += dy; at.x >= 0 && at.y >= 0 && at.x < w && at.y < h;
	     at.x += dx, at.y += dy, n++) {
		if (target_at(tour->disp, target_for(tour->disp, at)) != obj)
			break;
	}
	return n;
}

static lv_obj_tree_walk_res_t visit(lv_obj_t *obj, void *user)
{
	const struct tour *tour = user;
	struct gui_target t = { .obj = obj };
	lv_area_t all;
	lv_point_t at;

	if (lv_obj_is_hidden(obj))
		return LV_OBJ_TREE_WALK_SKIP_CHILDREN;
	if (!shows(obj, tour->disp, &t.shown))
		return LV_OBJ_TREE_WALK_NEXT;
	lv_obj_get_coords(obj, &all);
	t.whole = lv_area_get_width(&all) == lv_area_get_width(&t.shown) &&
		  lv_area_get_height(&all) == lv_area_get_height(&t.shown);
	for (at.y = t.shown.y1; at.y <= t.shown.y2; at.y += 4) {
		for (at.x = t.shown.x1; at.x <= t.shown.x2; at.x += 4) {
			const lv_obj_t *got = target_at(tour->disp, at);

			t.lost += got != obj && (got == NULL || !gui_target_is(got));
		}
	}
	at.x = (t.shown.x1 + t.shown.x2) / 2;
	at.y = (t.shown.y1 + t.shown.y2) / 2;
	t.across = 1 + reach(tour, obj, at, -1, 0) + reach(tour, obj, at, 1, 0);
	t.down = 1 + reach(tour, obj, at, 0, -1) + reach(tour, obj, at, 0, 1);
	tour->each(&t, tour->user);
	return LV_OBJ_TREE_WALK_NEXT;
}

void gui_target_each(lv_display_t *disp, void (*each)(const struct gui_target *t, void *user),
		     void *user)
{
	struct tour tour = { .disp = disp, .each = each, .user = user };

	lv_obj_tree_walk(lv_display_get_screen_active(disp), visit, &tour);
	lv_obj_tree_walk(lv_display_get_layer_top(disp), visit, &tour);
}
