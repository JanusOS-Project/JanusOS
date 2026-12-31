// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Build one Janus control from a validated plan on the GUI thread.
 */
#include "loader/plan.h"
#include "loader/bars.h"
#include "loader/gauge.h"
#include "loader/indicator.h"
#include "loader/scroller.h"
#include "loader/slider.h"
#include "loader/wheel.h"
#include "gui/scroll.h"
#include "gui/target.h"
#include "loader/loader.h"
#include "gui/text.h"
#include "text/text.h"

#include <string.h>

static int32_t number(const struct ui_node *node, enum ui_key key, int32_t fallback)
{
	const struct ui_field *field = ui_field(node, key);

	return field ? field->number : fallback;
}

static int32_t dimension(const struct ui_field *field)
{
	if (field->unit == UI_CONTENT)
		return LV_SIZE_CONTENT;
	if (field->unit == UI_PERCENT)
		return lv_pct(field->number);
	return field->number;
}

static void flag(lv_obj_t *obj, const struct ui_node *n, enum ui_key key,
		 void (*set)(lv_obj_t *, bool))
{
	const struct ui_field *field = ui_field(n, key);

	if (field)
		set(obj, field->number != 0);
}

static void geometry(lv_obj_t *obj, const struct ui_node *n)
{
	static const lv_align_t alignment[] = {
		LV_ALIGN_TOP_LEFT,    LV_ALIGN_TOP_MID,	   LV_ALIGN_TOP_RIGHT,
		LV_ALIGN_LEFT_MID,    LV_ALIGN_CENTER,	   LV_ALIGN_RIGHT_MID,
		LV_ALIGN_BOTTOM_LEFT, LV_ALIGN_BOTTOM_MID, LV_ALIGN_BOTTOM_RIGHT,
	};
	static const lv_scroll_snap_t snap[] = {
		LV_SCROLL_SNAP_NONE,
		LV_SCROLL_SNAP_START,
		LV_SCROLL_SNAP_END,
		LV_SCROLL_SNAP_CENTER,
	};
	const struct ui_field *w = ui_field(n, UI_WIDTH);
	const struct ui_field *h = ui_field(n, UI_HEIGHT);
	const struct ui_field *a = ui_field(n, UI_ALIGN);
	const struct ui_field *across = ui_field(n, UI_SNAP_X);
	const struct ui_field *down = ui_field(n, UI_SNAP_Y);

	if (w)
		lv_obj_set_width(obj, dimension(w));
	if (h)
		lv_obj_set_height(obj, dimension(h));
	if (a)
		lv_obj_set_align(obj, alignment[a->number]);
	if (ui_field(n, UI_X))
		lv_obj_set_x(obj, number(n, UI_X, 0));
	if (ui_field(n, UI_Y))
		lv_obj_set_y(obj, number(n, UI_Y, 0));
	if (across)
		lv_obj_set_scroll_snap_x(obj, snap[across->number]);
	if (down)
		lv_obj_set_scroll_snap_y(obj, snap[down->number]);
	flag(obj, n, UI_ONE_PAGE, lv_obj_set_scroll_one);
	flag(obj, n, UI_ELASTIC, lv_obj_set_scroll_elastic);
	flag(obj, n, UI_CLICKABLE, lv_obj_set_clickable);
	flag(obj, n, UI_SCROLLABLE, lv_obj_set_scrollable);
}

static void arrange(lv_obj_t *obj, const struct ui_node *n)
{
	static const lv_flex_align_t align[] = {
		LV_FLEX_ALIGN_START,	    LV_FLEX_ALIGN_END,		LV_FLEX_ALIGN_CENTER,
		LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_SPACE_AROUND, LV_FLEX_ALIGN_SPACE_BETWEEN,
	};
	const struct ui_field *gap = ui_field(n, UI_GAP);
	bool row = n->kind == UI_ROW || n->kind == UI_NAVIGATION_ROW || n->kind == UI_VALUE_ROW;
	bool stack = n->kind == UI_STACK || n->kind == UI_LIST || n->kind == UI_SECTION;
	bool column = number(n, UI_DIRECTION, !row);

	if (!row && !stack && !ui_field(n, UI_DIRECTION))
		return;
	lv_obj_set_flex_flow(obj, column ? LV_FLEX_FLOW_COLUMN : LV_FLEX_FLOW_ROW);
	if (ui_field(n, UI_MAIN) || row)
		lv_obj_set_style_flex_main_place(obj, align[number(n, UI_MAIN, 5)], 0);
	if (ui_field(n, UI_CROSS) || row)
		lv_obj_set_style_flex_cross_place(obj, align[number(n, UI_CROSS, 2)], 0);
	if (ui_field(n, UI_TRACK) || row)
		lv_obj_set_style_flex_track_place(obj, align[number(n, UI_TRACK, 2)], 0);
	if (gap) {
		if (column)
			lv_obj_set_style_pad_row(obj, gap->number, 0);
		else
			lv_obj_set_style_pad_column(obj, gap->number, 0);
	}
}

/*
 * Every label's text takes the text path (gui/text/text.c): templates and "@key" compiled, a
 * literal shown as it is, both normalized and broken into lines by the same rules. An empty or
 * absent literal is set directly: it has nothing to break, and a label that C code fills in later,
 * such as the power menu's battery level, must not be hidden for it or bound to show it again.
 */
static bool caption(lv_obj_t *label, const char *text, const char *name)
{
	if (text && (*text == '@' || strchr(text, '{')))
		return text_bind_in(label, text, name) == 0;
	if (text && *text)
		return gui_text_set(label, text) == 0;
	lv_label_set_text(label, "");
	return true;
}

static void check_switch(lv_observer_t *observer, lv_subject_t *subject)
{
	lv_obj_set_checked(lv_observer_get_target_obj(observer), lv_subject_get_int(subject) == 1);
}

/* A range Picker's numbers, which its object carries from its build until it is deleted: the
 * bounds the page declares, the limit a maxBind subject lowers, and the format of a line
 * (docs/architecture/input.md). Freed by range_deleted(), with the object. */
struct picker_range {
	int32_t min, max, limit;
	lv_roller_mode_t mode;
	char format[];
};

static void range_deleted(lv_event_t *e)
{
	lv_free(lv_event_get_user_data(e));
}

/* What an object carries for its callback cb, NULL without one, as crown.c finds a tree's
 * state. The object's user data is left to its users. */
static void *carried(lv_obj_t *obj, lv_event_cb_t cb)
{
	uint32_t n = obj ? lv_obj_get_event_count(obj) : 0;

	for (uint32_t i = 0; i < n; i++) {
		lv_event_dsc_t *d = lv_obj_get_event_dsc(obj, i);

		if (lv_event_dsc_get_cb(d) == cb)
			return lv_event_dsc_get_user_data(d);
	}
	return NULL;
}

/* The range of a range Picker, NULL for any other object: found by the callback that frees it */
static const struct picker_range *range_of(lv_obj_t *obj)
{
	return carried(obj, range_deleted);
}

bool plan_picker_value(lv_obj_t *obj, int32_t *value)
{
	const struct picker_range *range = range_of(obj);

	if (!lv_obj_check_type(obj, &lv_roller_class))
		return false;
	/* The roller's own index, which its infinite mode gives as the value's, whichever of its
	 * repeated pages shows it: an options Picker's index, or the value of a range Picker */
	*value = range ? range->min + (int32_t)lv_roller_get_selected(obj) :
			 (int32_t)lv_roller_get_selected(obj);
	return true;
}

static void captioned_event(lv_event_t *e);

/* Write the value of a captioned Picker over its caption: the line selected, of the first of
 * the pages an infinite roller repeats its options on. It is set directly, as the roller draws
 * it: the text path would keep the value before while a font's outlines are read. Nothing for
 * any other Picker. */
static void show_value(lv_obj_t *obj)
{
	lv_obj_t *box = carried(obj, captioned_event);
	const char *line = lv_roller_get_options(obj);

	if (!box)
		return;
	for (uint32_t i = lv_roller_get_selected(obj); i > 0; i--)
		line = strchr(line, '\n') + 1;
	lv_label_set_text_fmt(lv_obj_get_child(box, 0), "%.*s", (int)strcspn(line, "\n"), line);
}

/*
 * A captioned Picker as the crown's target, which its focused state says, shows the roller's
 * lines, and otherwise its value over its caption, in a box of their own. The press that makes
 * it the target does no more unless the finger turns it: the wheel would take the lift for a tap
 * on an option the box was in front of. So the lift is kept from it, and the pressed state it
 * would end is ended here. The box remembers such a press in a state of its own.
 */
static void captioned_event(lv_event_t *e)
{
	lv_obj_t *obj = lv_event_get_current_target(e), *box = lv_event_get_user_data(e);
	bool target = lv_obj_has_state(obj, LV_STATE_FOCUSED);

	switch (lv_event_get_code(e)) {
	case LV_EVENT_STATE_CHANGED:
		if (lv_obj_is_hidden(box) == target)
			return;
		if (!target)
			show_value(obj);
		lv_obj_set_hidden(box, target);
		return;
	case LV_EVENT_PRESSED:
		lv_obj_set_state(box, LV_STATE_USER_1, !target);
		return;
	case LV_EVENT_RELEASED:
	case LV_EVENT_PRESS_LOST:
		if (!lv_obj_has_state(box, LV_STATE_USER_1) || wheel_dragged(obj))
			return;
		lv_obj_remove_state(obj, LV_STATE_PRESSED);
		lv_event_stop_processing(e);
		return;
	default:
		return;
	}
}

/* The options of a range Picker, from its min to its limit with its format, one value per
 * line, for lv_roller_set_options() to copy: a buffer of LVGL's, NULL without memory for it */
static char *range_options(const struct picker_range *r)
{
	/* A line is its format, whose %d becomes a value of at most six characters with its sign */
	size_t line = strlen(r->format) + 12;
	char *options = lv_malloc(line * (size_t)(r->limit - r->min + 1));
	char *p = options;

	if (!options)
		return NULL;
	for (int32_t v = r->min; v <= r->limit; v++) {
		lv_snprintf(p, line, r->format, v);
		p += strlen(p);
		*p++ = '\n';
	}
	p[-1] = 0;
	return options;
}

/* Give a range Picker its options, min to limit, and show value: the value itself when the
 * limit allows it, else the limit. The roller copies the options, so the buffer is gone by
 * then. Neither call sends LV_EVENT_VALUE_CHANGED. False without memory for the options, in
 * which case the roller keeps what it had. */
static bool range_show(lv_obj_t *obj, struct picker_range *r, int32_t value)
{
	char *options = range_options(r);

	if (!options)
		return false;
	if (value > r->limit)
		value = r->limit;
	lv_roller_set_options(obj, options, r->mode);
	lv_free(options);
	wheel_show(obj, (uint32_t)(value - r->min));
	show_value(obj);
	return true;
}

/* v, no less than low and no greater than high */
static int32_t within(int32_t low, int32_t v, int32_t high)
{
	if (v < low)
		return low;
	if (v > high)
		return high;
	return v;
}

/* The maxBind subject changed: the limit follows its value within min and max, and the
 * options are made again. What the Picker shows stays when the new limit allows it and
 * becomes the limit otherwise, and nothing is told: the application owns the model, and
 * clamps its own state. Without memory for the new options the old ones stay, with the
 * limit that made them, until the subject changes again. */
static void limit_changed(lv_observer_t *observer, lv_subject_t *subject)
{
	lv_obj_t *obj = lv_observer_get_target_obj(observer);
	struct picker_range *r = lv_observer_get_user_data(observer);
	int32_t most = within(r->min, lv_subject_get_int(subject), r->max);
	int32_t was = r->limit;
	int32_t shown = r->min;

	/* The observer runs once as it is attached, with the limit the build already made the
	 * options to */
	if (most == r->limit)
		return;
	/* What the Picker shows now, before its options are made again */
	plan_picker_value(obj, &shown);
	r->limit = most;
	if (!range_show(obj, r, shown))
		r->limit = was;
}

/* Show a bound value: an option's index, or a range Picker's number, which the limit holds */
static void take_value(lv_obj_t *obj, int32_t i)
{
	const struct picker_range *r = range_of(obj);

	if (r)
		i = within(r->min, i, r->limit) - r->min;
	if (i >= 0 && (uint32_t)i < lv_roller_get_option_count(obj) &&
	    (uint32_t)i != lv_roller_get_selected(obj))
		wheel_show(obj, (uint32_t)i);
	show_value(obj);
}

/* A step of the wait of a bound value, over as the options are at rest */
static void wait_for_rest(void *var, int32_t step)
{
	int32_t value = (int32_t)(intptr_t)lv_anim_get_user_data(lv_anim_get(var, wait_for_rest));

	(void)step;
	if (wheel_moving(var))
		return;
	lv_anim_delete(var, wait_for_rest);
	take_value(var, value);
}

/*
 * The bind subject changed. While the user moves the options its value waits, the newest alone: it
 * may be one that onChange told some turns ago, and taking it would end the motion and take those
 * turns back. The wait is an animation of the Picker's own, for its steps, and goes with the
 * Picker; without memory for one the value shows at once.
 */
static void select_item(lv_observer_t *observer, lv_subject_t *subject)
{
	lv_obj_t *obj = lv_observer_get_target_obj(observer);
	int32_t value = lv_subject_get_int(subject);
	lv_anim_t a;

	lv_anim_delete(obj, wait_for_rest);
	if (wheel_moving(obj)) {
		lv_anim_init(&a);
		lv_anim_set_var(&a, obj);
		lv_anim_set_exec_cb(&a, wait_for_rest);
		lv_anim_set_user_data(&a, (void *)(intptr_t)value);
		lv_anim_set_values(&a, 0, 1000);
		lv_anim_set_duration(&a, 1000);
		lv_anim_set_repeat_count(&a, LV_ANIM_REPEAT_INFINITE);
		lv_anim_set_early_apply(&a, false);
		if (lv_anim_start(&a))
			return;
	}
	take_value(obj, value);
}

static bool bind_selected(lv_obj_t *obj, lv_subject_t *subject)
{
	return lv_subject_add_observer_obj(subject, select_item, obj, NULL) != NULL;
}

/* An options Picker: its lines as they are, and its index from selected or its bind subject */
static bool bind_options(lv_obj_t *obj, const struct ui_node *n, lv_subject_t *subject,
			 lv_roller_mode_t mode)
{
	lv_roller_set_options(obj, ui_text(n, UI_OPTIONS), mode);
	if (subject)
		return bind_selected(obj, subject);
	wheel_show(obj, (uint32_t)number(n, UI_SELECTED, 0));
	show_value(obj);
	return true;
}

/* A range Picker (docs/architecture/input.md): its options generated from min to limit with
 * its format, each value clamped to the limit when selected, and a maxBind subject lowering
 * the limit. Its numbers go with the object. The options are made to the limit the maxBind
 * subject holds when the Picker is built, so a build that cannot make them fails; the
 * maxBind observer then comes before the bind one, as the limit selects what the value may. */
static bool bind_range(const struct page_plan *plan, lv_obj_t *obj, const struct ui_node *n,
		       lv_subject_t *subject, lv_roller_mode_t mode)
{
	const char *format = ui_text(n, UI_FORMAT);
	lv_subject_t *most = plan_bound(plan, n, UI_MAX_BIND, PLAN_NUMBER);
	struct picker_range *r;

	if (ui_field(n, UI_MAX_BIND) && !most)
		return false;
	if (!format)
		format = "%d";
	r = lv_malloc_zeroed(sizeof(*r) + strlen(format) + 1);
	if (!r)
		return false;
	r->min = number(n, UI_MIN, 0);
	r->max = number(n, UI_MAX, 0);
	r->limit = most ? within(r->min, lv_subject_get_int(most), r->max) : r->max;
	r->mode = mode;
	strcpy(r->format, format);
	if (!lv_obj_add_event_cb(obj, range_deleted, LV_EVENT_DELETE, r)) {
		lv_free(r);
		return false;
	}
	if (!range_show(obj, r, number(n, UI_SELECTED, r->min)))
		return false;
	if (most && !lv_subject_add_observer_obj(most, limit_changed, obj, r))
		return false;
	if (subject)
		return bind_selected(obj, subject);
	return true;
}

/* Controls observe data center subjects. Only an event delivered to the
 * application can change the underlying model. */
static bool bind_value(const struct page_plan *plan, lv_obj_t *obj, const struct ui_node *n)
{
	const char *format = ui_text(n, UI_FORMAT);
	bool numeric = format || n->kind == UI_SWITCH || n->kind == UI_PICKER;
	lv_subject_t *subject;

	/* Values as shapes find what they show themselves */
	switch (n->kind) {
	case UI_GAUGE:
		return gauge_attach(plan, n, obj);
	case UI_SLIDER:
		return slider_attach(plan, n, obj);
	case UI_BARS:
		return bars_attach(plan, n, obj);
	default:
		break;
	}
	subject = plan_bound(plan, n, UI_BIND, numeric ? PLAN_NUMBER : PLAN_TEXT);
	if (ui_field(n, UI_BIND) && !subject)
		return false;
	switch (n->kind) {
	case UI_SWITCH:
		if (subject)
			return lv_subject_add_observer_obj(subject, check_switch, obj, NULL) !=
			       NULL;
		lv_obj_set_checked(obj, number(n, UI_CHECKED, false));
		return true;
	case UI_PICKER:
		/* wrap="true" steps the options round, by touch and by crown */
		if (ui_text(n, UI_OPTIONS))
			return bind_options(obj, n, subject,
					    number(n, UI_WRAP, 0) ? LV_ROLLER_MODE_INFINITE :
								    LV_ROLLER_MODE_NORMAL);
		return bind_range(plan, obj, n, subject,
				  number(n, UI_WRAP, 0) ? LV_ROLLER_MODE_INFINITE :
							  LV_ROLLER_MODE_NORMAL);
	case UI_LABEL:
	case UI_VALUE_ROW:
	case UI_HEADER:
		/* An INT, STRING or POINTER value takes the text path; any other, LVGL's binding */
		if (subject)
			return text_bind_value(obj, subject, format) == 0 ||
			       lv_label_bind_text(obj, subject, format) != NULL;
		return caption(obj, ui_text(n, n->kind == UI_VALUE_ROW ? UI_VALUE : UI_CAPTION),
			       plan_name(plan));
	default:
		return true;
	}
}

static lv_obj_t *make_label(lv_obj_t *parent)
{
	lv_obj_t *obj = lv_label_create(parent);

	if (obj)
		lv_label_set_text_static(obj, "");
	return obj;
}

/* The system's switch: its track off and on, and how much of it the knob leaves all around */
#define SWITCH_OFF  0x39393d
#define SWITCH_ON   0x30d158
#define SWITCH_EDGE 3

/*
 * A capsule with a white disc, which the renderer moves from end to end as the state changes. The
 * theme paints the state on an indicator that covers the track. Here the track itself has the
 * state's color, for background and checkedBackground of a page to be the ones that show.
 */
static lv_obj_t *make_switch(lv_obj_t *parent)
{
	static lv_style_t track, on, knob;
	static bool made;
	lv_obj_t *obj = lv_switch_create(parent);

	if (!obj)
		return NULL;
	if (!made) {
		made = true;
		lv_style_init(&track);
		lv_style_set_bg_color(&track, lv_color_hex(SWITCH_OFF));
		lv_style_set_bg_opa(&track, LV_OPA_COVER);
		lv_style_set_radius(&track, LV_RADIUS_CIRCLE);
		lv_style_init(&on);
		lv_style_set_bg_color(&on, lv_color_hex(SWITCH_ON));
		lv_style_init(&knob);
		lv_style_set_bg_color(&knob, lv_color_white());
		lv_style_set_bg_opa(&knob, LV_OPA_COVER);
		lv_style_set_radius(&knob, LV_RADIUS_CIRCLE);
		lv_style_set_pad_all(&knob, -SWITCH_EDGE);
	}
	lv_obj_remove_style(obj, NULL, LV_PART_INDICATOR | LV_STATE_ANY);
	lv_obj_add_style(obj, &track, 0);
	lv_obj_add_style(obj, &on, LV_STATE_CHECKED);
	lv_obj_add_style(obj, &knob, LV_PART_KNOB);
	return obj;
}

/* The label of a captioned Picker's box for its value or its caption, as wide as the options
 * and aligned as they are */
static lv_obj_t *make_line(lv_obj_t *box, const char *name)
{
	lv_obj_t *label = make_label(box);

	if (label) {
		lv_obj_set_name(label, name);
		lv_obj_set_width(label, lv_pct(100));
	}
	return label;
}

/* Give a Picker a caption (docs/architecture/input.md): the box captioned_event() shows, its
 * value over its caption, centered together, in the text style the Picker names. The roller's
 * lines are transparent while the box shows, so nothing it lays out changes with the target. */
static bool make_caption(const struct page_plan *plan, const struct ui_node *n, lv_obj_t *obj)
{
	const char *style = ui_text(n, UI_CAPTION_TEXT_STYLE);
	const struct ui_field *color = ui_field(n, UI_CAPTION_TEXT_COLOR);
	lv_obj_t *box = lv_obj_create(obj), *value, *label;
	struct plan_text_style text;

	if (!box)
		return false;
	lv_obj_remove_style_all(box);
	lv_obj_set_clickable(box, false);
	lv_obj_set_scrollable(box, false);
	lv_obj_set_size(box, lv_pct(100), LV_SIZE_CONTENT);
	lv_obj_center(box);
	lv_obj_set_flex_flow(box, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_style_text_font(box, lv_obj_get_style_text_font(obj, LV_PART_SELECTED), 0);
	lv_obj_set_style_text_letter_space(
		box, lv_obj_get_style_text_letter_space(obj, LV_PART_SELECTED), 0);
	lv_obj_set_style_text_opa(box, LV_OPA_COVER, 0);
	lv_obj_set_style_text_opa(obj, LV_OPA_TRANSP, 0);
	lv_obj_set_style_text_opa(obj, LV_OPA_COVER, LV_STATE_FOCUSED);
	value = make_line(box, "value");
	label = make_line(box, "caption");
	if (!value || !label)
		return false;
	/* One line, as the roller draws an option however long */
	lv_label_set_long_mode(value, LV_LABEL_LONG_MODE_CLIP);
	if (style) {
		if (!plan_text_style(plan, style, &text))
			return false;
		plan_set_text_style(label, NULL, &text);
	}
	if (color)
		lv_obj_set_style_text_color(label, lv_color_hex(color->number), 0);
	return caption(label, ui_text(n, UI_PICKER_CAPTION), plan_name(plan)) &&
	       lv_obj_add_event_cb(obj, captioned_event, LV_EVENT_ALL | LV_EVENT_PREPROCESS, box);
}

/* No optionTextColor: the options have the Picker's own */
#define OWN_COLOR UINT32_MAX

/* A roller's text, which draw_options() draws in place of LVGL */
static void leave_text(lv_event_t *e)
{
	lv_event_stop_processing(e);
}

/*
 * Draw the options of a Picker with a look of its own, each of them whole and in one text style:
 * the Picker's own for the one within half a row of the middle, and the options' for the others.
 * LVGL draws the options' and over it, in a band in the middle, the Picker's, which cuts the
 * figures of both as they turn: leave_text() and a transparent selected line keep it from that.
 * The color goes over from one to the other on the way to half a row. Where a page has left room
 * behind the options at rest, one that leaves is gone before the Picker's edge cuts it. At rest
 * nothing of this shows.
 */
static void draw_options(lv_event_t *e)
{
	lv_obj_t *obj = lv_event_get_current_target(e), *label = lv_obj_get_child(obj, 0);
	uint32_t named = (uint32_t)(uintptr_t)lv_event_get_user_data(e);
	lv_layer_t *layer = lv_event_get_layer(e);
	int32_t border = lv_obj_get_style_border_width(obj, LV_PART_MAIN);
	int32_t small, large, row, middle, half, edge, y;
	const char *line = lv_label_get_text(label);
	lv_draw_label_dsc_t value, option;
	lv_area_t area, lines;
	lv_opa_t opa;

	lv_draw_label_dsc_init(&option);
	option.base.layer = layer;
	lv_obj_init_draw_label_dsc(obj, LV_PART_MAIN, &option);
	option.flag |= LV_TEXT_FLAG_EXPAND;
	opa = option.opa;
	/* A caption is in the place of the options */
	if (opa <= LV_OPA_MIN)
		return;
	value = option;
	value.font = lv_obj_get_style_text_font(obj, LV_PART_SELECTED);
	value.letter_space = lv_obj_get_style_text_letter_space(obj, LV_PART_SELECTED);
	value.color = lv_obj_get_style_text_color(obj, LV_PART_SELECTED);
	if (named != OWN_COLOR)
		option.color = lv_color_hex(named);
	small = lv_font_get_line_height(option.font);
	large = lv_font_get_line_height(value.font);
	row = small + option.line_space;
	lv_obj_get_coords(obj, &area);
	lv_obj_get_coords(label, &lines);
	half = lv_area_get_height(&area) / 2;
	middle = area.y1 + half;
	/* As far from the middle as an option gets whole: figures are half as high as their line */
	edge = half - border - small / 4;
	area.x1 += lv_obj_get_style_pad_left(obj, LV_PART_MAIN) + border;
	area.x2 -= lv_obj_get_style_pad_right(obj, LV_PART_MAIN) + border;
	y = lines.y1 + small / 2;
	for (; row > 0 && line && y - middle < half + small; y += row) {
		uint32_t length = (uint32_t)strcspn(line, "\n");
		int32_t away = LV_ABS(y - middle);
		bool own = 2 * away < row;
		lv_draw_label_dsc_t *look = own ? &value : &option;
		lv_color_t color = look->color;

		if (own)
			look->color = lv_color_mix(option.color, color,
						   (uint8_t)(2 * away * LV_OPA_COVER / row));
		else if (away > row && edge > row)
			look->opa = away < edge ? opa * (edge - away) / (edge - row) : 0;
		else
			look->opa = opa;
		if (length && away < half + small) {
			area.y1 = y - (own ? large : small) / 2;
			area.y2 = area.y1 + (own ? large : small) - 1;
			look->text = line;
			look->text_length = length;
			lv_draw_label(layer, look, &area);
		}
		look->color = color;
		line = line[length] ? line + length + 1 : NULL;
	}
}

/*
 * Give a Picker its caption and the look of the lines around the selected one, where it names
 * any (docs/architecture/input.md). The selected line then has the Picker's own text style and
 * color, without the theme's band. The roller spaces its rows and counts its repeated pages by
 * the font of the lines around it, so this comes before the options.
 */
static bool picker_look(const struct page_plan *plan, const struct ui_node *n, lv_obj_t *obj)
{
	const char *style = ui_text(n, UI_OPTION_TEXT_STYLE);
	const struct ui_field *color = ui_field(n, UI_OPTION_TEXT_COLOR);
	bool captioned = ui_field(n, UI_PICKER_CAPTION);
	struct plan_text_style text;

	if (!style && !color && !captioned)
		return true;
	lv_obj_remove_theme(obj, LV_PART_SELECTED);
	if (style) {
		if (!plan_text_style(plan, style, &text))
			return false;
		lv_obj_set_style_text_font(obj, lv_obj_get_style_text_font(obj, LV_PART_MAIN),
					   LV_PART_SELECTED);
		lv_obj_set_style_text_letter_space(
			obj, lv_obj_get_style_text_letter_space(obj, LV_PART_MAIN),
			LV_PART_SELECTED);
		lv_obj_set_style_text_font(obj, text.view, 0);
		lv_obj_set_style_text_letter_space(obj, text.letter_spacing, 0);
	}
	lv_obj_set_style_text_opa(obj, LV_OPA_TRANSP, LV_PART_SELECTED);
	if (!lv_obj_add_event_cb(lv_obj_get_child(obj, 0), leave_text,
				 LV_EVENT_DRAW_MAIN | LV_EVENT_PREPROCESS, NULL) ||
	    !lv_obj_add_event_cb(obj, draw_options, LV_EVENT_DRAW_POST,
				 (void *)(uintptr_t)(color ? (uint32_t)color->number : OWN_COLOR)))
		return false;
	return !captioned || make_caption(plan, n, obj);
}

static bool make_row(const struct page_plan *plan, lv_obj_t *obj, const struct ui_node *node)
{
	lv_obj_t *label = make_label(obj);
	lv_obj_t *value = make_label(obj);

	if (!label || !value || !caption(label, ui_text(node, UI_CAPTION), plan_name(plan)))
		return false;
	lv_obj_set_name(label, "caption");
	lv_obj_set_flex_grow(label, 1);
	lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_DOTS);
	if (node->kind == UI_NAVIGATION_ROW) {
		lv_obj_set_name(value, "disclosure");
		lv_obj_set_style_text_font(value, &lv_font_montserrat_16, 0);
		lv_label_set_text_static(value, LV_SYMBOL_RIGHT);
	} else {
		lv_obj_set_name(value, "value");
		if (!bind_value(plan, value, node))
			return false;
	}
	return true;
}

/* A press on a clickable object makes LVGL give it the focused state itself, and take it
 * from the object pressed before, unless the object says not to. In a tree the loader builds
 * the focused state belongs to the crown targets alone, so every object there says not to:
 * the crown target in use keeps the state whatever else is pressed. Setting the state on the
 * target takes nothing from this flag; the flag only keeps LVGL from sending the events of
 * its own click focus. */
void plan_unfocusable(lv_obj_t *obj)
{
	uint32_t n = lv_obj_get_child_count(obj);

	lv_obj_set_click_focusable(obj, false);
	for (uint32_t i = 0; i < n; i++)
		plan_unfocusable(lv_obj_get_child(obj, (int32_t)i));
}

/* A row takes taps when it is a destination, has an action, opens a page or closes its own */
static bool row_taps(const struct ui_node *node)
{
	return node->kind == UI_NAVIGATION_ROW || ui_field(node, UI_ON_TAP) ||
	       ui_field(node, UI_PAGE) || number(node, UI_CLOSE, 0);
}

lv_obj_t *plan_control(const struct page_plan *plan, const struct ui_node *node, lv_obj_t *parent)
{
	lv_obj_t *obj;

	(void)plan;
	switch (node->kind) {
	case UI_CUSTOM:
		return plan_widget(node->custom, parent);
	case UI_BUTTON:
		obj = lv_button_create(parent);
		/* The theme's look of a finger makes room for the size */
		if (obj && ui_field(node, UI_PRESSED_SCALE))
			lv_obj_remove_style(obj, NULL, LV_PART_MAIN | LV_STATE_PRESSED);
		return obj;
	case UI_GAUGE:
	case UI_BARS:
		obj = node->kind == UI_GAUGE ? gauge_create(parent) : bars_create(parent);
		if (obj)
			lv_obj_set_clickable(obj, ui_takes_taps(node));
		return obj;
	case UI_SLIDER:
		return slider_create(parent);
	case UI_LABEL:
	case UI_HEADER:
		return make_label(parent);
	case UI_SWITCH:
		return make_switch(parent);
	case UI_PICKER:
		return lv_roller_create(parent);
	case UI_IMAGE:
		return lv_image_create(parent);
	default:
		break;
	}
	obj = lv_obj_create(parent);
	if (!obj)
		return NULL;
	if (node->kind == UI_LIST || node->kind == UI_SECTION || node->kind == UI_ROW ||
	    node->kind == UI_NAVIGATION_ROW || node->kind == UI_VALUE_ROW ||
	    node->kind == UI_SPACER) {
		lv_obj_remove_style_all(obj);
		lv_obj_set_size(obj, lv_pct(100),
				node->kind == UI_LIST ? lv_pct(100) : LV_SIZE_CONTENT);
		lv_obj_set_scrollable(obj, node->kind == UI_LIST);
		lv_obj_set_clickable(obj, row_taps(node));
	}
	return obj;
}

/* Whether the content of a list runs, and scrolls, across */
static bool runs_across(const struct ui_node *n)
{
	const struct ui_field *direction = ui_field(n, UI_DIRECTION);

	return direction && !direction->number;
}

/* What the element is for a finger (gui/target.h). One that takes no taps lies on what does, if
 * that is around it: a tap there is for that one, unless a finger scrolls the element */
static void touch(const struct ui_node *n, lv_obj_t *obj)
{
	const lv_obj_t *around = lv_obj_get_parent(obj);

	if (ui_takes_taps(n)) {
		gui_target_set(obj, true);
		return;
	}
	if (n->kind == UI_CUSTOM || !lv_obj_is_clickable(obj))
		return;
	gui_target_set(obj, false);
	while (around && !gui_target_is(around))
		around = lv_obj_get_parent(around);
	if (around && !scroller_by_design(n))
		lv_obj_set_clickable(obj, false);
}

/* What scrolls by design has the system's way past its ends and its indicator, the scroller first
 * (scroller_attach()). LVGL's own bar shows nowhere, not even where an object scrolls only because
 * LVGL lets every object; one without children has none to turn off. */
static bool scrolls(const struct page_plan *plan, const struct ui_node *n, lv_obj_t *obj)
{
	if (lv_obj_is_scrollable(obj) && n->kind != UI_LABEL && n->kind != UI_HEADER &&
	    n->kind != UI_IMAGE) {
		lv_obj_set_scrollbar_mode(obj, LV_SCROLLBAR_MODE_OFF);
		/* The theme changes its look as the object scrolls, though it does not show */
		lv_obj_remove_style(obj, NULL, LV_PART_SCROLLBAR | LV_STATE_ANY);
	}
	return !scroller_by_design(n) ||
	       (scroller_attach(obj, n) && indicator_attach(obj, n, plan));
}

bool plan_apply(const struct page_plan *plan, const struct ui_node *n, lv_obj_t *obj)
{
	const char *name = plan_name(plan);
	const char *id = ui_text(n, UI_ID);

	if (id)
		lv_obj_set_name(obj, id);
	else if (!n->depth && lv_obj_get_parent(obj)) {
		char generated[160];

		lv_snprintf(generated, sizeof(generated), "%s_#", name);
		lv_obj_set_name(obj, generated);
	}
	if (!plan_styles(plan, n, obj) || !plan_paint(plan, n, obj, NULL))
		return false;
	geometry(obj, n);
	arrange(obj, n);
	touch(n, obj);
	if (!scrolls(plan, n, obj))
		return false;
	if ((n->kind == UI_LIST || n->kind == UI_SCROLL) && !runs_across(n) &&
	    !gui_scroll_picture(obj))
		return false;
	if (n->kind == UI_IMAGE) {
		const struct ui_node *image =
			ui_resource(plan_source(plan), UI_IMAGE_SOURCE, ui_text(n, UI_SRC));
		char path[132];

		if (!image)
			return false;
		lv_snprintf(path, sizeof(path), "S:%s", ui_text(image, UI_SRC));
		lv_image_set_src(obj, path);
		if (!lv_image_get_src(obj))
			return false;
	} else if (n->kind == UI_NAVIGATION_ROW || n->kind == UI_VALUE_ROW) {
		if (!make_row(plan, obj, n))
			return false;
	} else if (n->kind == UI_CUSTOM) {
		if (!plan_apply_widget(n, obj, name))
			return false;
	} else if ((n->kind == UI_PICKER && !wheel_attach(obj, n)) || !picker_look(plan, n, obj) ||
		   !bind_value(plan, obj, n)) {
		return false;
	}
	/* The close after the actions, so that a click publishes them first (plan_close()) */
	return plan_press_look(plan, n, obj) && plan_events(n, obj, name) &&
	       plan_navigate(obj, ui_text(n, UI_PAGE)) && plan_close(obj, ui_field(n, UI_CLOSE));
}
