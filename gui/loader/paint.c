// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Apply the same typed properties to reusable styles and widget overrides.
 */
#include "loader/plan.h"
#include "loader/loader.h"
#include "osal/log.h"

#include <string.h>

LOG_MODULE_DECLARE(gui, CONFIG_JANUS_GUI_LOG_LEVEL);

enum visual_state {
	NORMAL,
	PRESSED,
	CHECKED,
	DISABLED,
	FOCUSED,
};

static const lv_state_t states[PAGE_STATES] = {
	[NORMAL] = LV_STATE_DEFAULT,
	[PRESSED] = LV_STATE_PRESSED,
	[CHECKED] = LV_STATE_CHECKED,
	[DISABLED] = LV_STATE_DISABLED,
	/* The active crown target of a page, and nothing else: LVGL's focused state carries it
	 * (docs/architecture/input.md) */
	[FOCUSED] = LV_STATE_FOCUSED,
};

struct mapping {
	lv_style_prop_t property;
	uint8_t state;
};

static const struct mapping paint[] = {
	[UI_PADDING_LEFT] = { LV_STYLE_PAD_LEFT },
	[UI_PADDING_RIGHT] = { LV_STYLE_PAD_RIGHT },
	[UI_PADDING_TOP] = { LV_STYLE_PAD_TOP },
	[UI_PADDING_BOTTOM] = { LV_STYLE_PAD_BOTTOM },
	[UI_BACKGROUND] = { LV_STYLE_BG_COLOR },
	[UI_BACKGROUND_OPACITY] = { LV_STYLE_BG_OPA },
	[UI_OPACITY] = { LV_STYLE_OPA },
	[UI_PRESSED_BACKGROUND] = { LV_STYLE_BG_COLOR, PRESSED },
	[UI_CHECKED_BACKGROUND] = { LV_STYLE_BG_COLOR, CHECKED },
	[UI_FOCUSED_BACKGROUND] = { LV_STYLE_BG_COLOR, FOCUSED },
	[UI_RADIUS] = { LV_STYLE_RADIUS },
	[UI_BORDER_WIDTH] = { LV_STYLE_BORDER_WIDTH },
	[UI_BORDER_COLOR] = { LV_STYLE_BORDER_COLOR },
	[UI_CHECKED_BORDER_COLOR] = { LV_STYLE_BORDER_COLOR, CHECKED },
	[UI_FOCUSED_BORDER_COLOR] = { LV_STYLE_BORDER_COLOR, FOCUSED },
	[UI_BORDER_TOP] = { LV_STYLE_BORDER_POST },
	[UI_TEXT_FONT] = { LV_STYLE_TEXT_FONT },
	[UI_TEXT_COLOR] = { LV_STYLE_TEXT_COLOR },
	[UI_CHECKED_TEXT_COLOR] = { LV_STYLE_TEXT_COLOR, CHECKED },
	[UI_DISABLED_TEXT_COLOR] = { LV_STYLE_TEXT_COLOR, DISABLED },
	[UI_FOCUSED_TEXT_COLOR] = { LV_STYLE_TEXT_COLOR, FOCUSED },
	[UI_LETTER_SPACING] = { LV_STYLE_TEXT_LETTER_SPACE },
	[UI_LINE_SPACING] = { LV_STYLE_TEXT_LINE_SPACE },
	[UI_TEXT_ALIGN] = { LV_STYLE_TEXT_ALIGN },
};

/* The pressed look of what names none, how much darker it is with all it holds, and how much of
 * the display it may cover, in percent: more is a page or its ground, on which it would flash */
#define PRESS_DARKER LV_OPA_40
#define PRESS_MOST   50
static lv_style_t s_pressed;
static bool s_pressed_set;

/* A finger goes down on an element that takes taps, which looks pressed right after this: it has
 * the look from then on */
static void press_look(lv_event_t *e)
{
	lv_obj_t *obj = lv_event_get_current_target(e);
	lv_display_t *display = lv_obj_get_display(obj);
	int32_t all = lv_display_get_horizontal_resolution(display) *
		      lv_display_get_vertical_resolution(display);

	if (lv_obj_get_width(obj) * lv_obj_get_height(obj) > all / 100 * PRESS_MOST)
		return;
	if (!s_pressed_set) {
		s_pressed_set = true;
		lv_style_init(&s_pressed);
		lv_style_set_recolor(&s_pressed, lv_color_black());
		lv_style_set_recolor_opa(&s_pressed, PRESS_DARKER);
	}
	lv_obj_remove_event_cb(obj, press_look);
	lv_obj_add_style(obj, &s_pressed, LV_STATE_PRESSED);
}

bool plan_takes_taps(const struct ui_node *node)
{
	static const enum ui_key keys[] = { UI_ON_TAP, UI_ON_PRESS, UI_ON_RELEASE, UI_ON_HOLD,
					    UI_PAGE };
	const struct ui_field *close = ui_field(node, UI_CLOSE);
	const struct ui_field *clickable = ui_field(node, UI_CLICKABLE);

	for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
		if (ui_field(node, keys[i]))
			return true;
	}
	return node->kind == UI_BUTTON || node->kind == UI_NAVIGATION_ROW ||
	       node->kind == UI_SWITCH || node->kind == UI_PICKER || (close && close->number) ||
	       (clickable && clickable->number);
}

/* The next Style of a list of names, past which it moves the list; NULL for a name that is none */
static const struct page_style *next_style(const struct page_plan *plan, const char **list)
{
	char key[64];
	size_t len = strcspn(*list, " ");

	if (len >= sizeof(key))
		return NULL;
	memcpy(key, *list, len);
	key[len] = 0;
	*list += len;
	if (**list)
		(*list)++;
	return plan_style(plan, key);
}

bool plan_press_look(const struct page_plan *plan, const struct ui_node *node, lv_obj_t *obj)
{
	const char *list = ui_text(node, UI_STYLES);
	const struct page_style *style;

	/* A Picker shows a finger itself, and the theme has a look for a Button */
	if (node->kind == UI_PICKER || node->kind == UI_BUTTON || !plan_takes_taps(node) ||
	    ui_field(node, UI_PRESSED_BACKGROUND))
		return true;
	while (list && *list) {
		style = next_style(plan, &list);
		if (style && !lv_style_is_empty(&style->state[PRESSED]))
			return true;
	}
	return lv_obj_add_event_cb(obj, press_look, LV_EVENT_PRESSED | LV_EVENT_PREPROCESS, NULL);
}

static void put(lv_obj_t *obj, struct page_style *style, enum ui_key key, lv_style_value_t value)
{
	const struct mapping *m = &paint[key];

	if (style)
		lv_style_set_prop(&style->state[m->state], m->property, value);
	else
		lv_obj_set_local_style_prop(obj, m->property, value, states[m->state]);
}

static void padding(lv_obj_t *obj, struct page_style *style, const struct ui_node *node,
		    enum ui_key edge, enum ui_key axis)
{
	const struct ui_field *p = ui_field(node, edge);

	if (!p)
		p = ui_field(node, axis);
	if (!p)
		p = ui_field(node, UI_PADDING);
	if (p)
		put(obj, style, edge, (lv_style_value_t){ .num = p->number });
}

void plan_set_text_style(lv_obj_t *obj, lv_style_t *style, const struct plan_text_style *text)
{
	/* Never below 0: lv_text_get_size_attributes() casts the line spacing to unsigned */
	lv_style_value_t font = { .ptr = text->view };
	lv_style_value_t letter = { .num = text->letter_spacing };
	lv_style_value_t line = { .num = LV_MAX(0, text->line_height - text->view->line_height) };

	if (!style) {
		lv_obj_set_local_style_prop(obj, LV_STYLE_TEXT_FONT, font, LV_STATE_DEFAULT);
		lv_obj_set_local_style_prop(obj, LV_STYLE_TEXT_LETTER_SPACE, letter,
					    LV_STATE_DEFAULT);
		lv_obj_set_local_style_prop(obj, LV_STYLE_TEXT_LINE_SPACE, line, LV_STATE_DEFAULT);
	} else {
		lv_style_set_prop(style, LV_STYLE_TEXT_FONT, font);
		lv_style_set_prop(style, LV_STYLE_TEXT_LETTER_SPACE, letter);
		lv_style_set_prop(style, LV_STYLE_TEXT_LINE_SPACE, line);
	}
}

bool plan_paint(const struct page_plan *plan, const struct ui_node *node, lv_obj_t *obj,
		struct page_style *style)
{
	static const lv_text_align_t align[] = { LV_TEXT_ALIGN_LEFT, LV_TEXT_ALIGN_CENTER,
						 LV_TEXT_ALIGN_RIGHT, LV_TEXT_ALIGN_AUTO };
	const struct ui_field *text_style = ui_field(node, UI_TEXT_STYLE);

	/* The text style first, so that the element's own letter and line spacing win over the
	 * style's whatever the attribute order, as a padding side wins over padding */
	if (text_style) {
		struct plan_text_style text;

		if (!plan_text_style(plan, text_style->text, &text))
			return false;
		/* A Style's text properties are its normal state's */
		plan_set_text_style(obj, style ? &style->state[NORMAL] : NULL, &text);
	}
	/* Specific sides always win regardless of XML attribute order. */
	padding(obj, style, node, UI_PADDING_LEFT, UI_PADDING_X);
	padding(obj, style, node, UI_PADDING_RIGHT, UI_PADDING_X);
	padding(obj, style, node, UI_PADDING_TOP, UI_PADDING_Y);
	padding(obj, style, node, UI_PADDING_BOTTOM, UI_PADDING_Y);
	for (size_t i = 0; i < node->count; i++) {
		const struct ui_field *f = &node->fields[i];
		lv_style_value_t value = { .num = f->number };

		if (f->key < UI_BACKGROUND || f->key > UI_TEXT_ALIGN)
			continue;
		if (f->key == UI_TEXT_FONT) {
			value.ptr = plan_font(plan, f->text);
			if (!value.ptr)
				return false;
		} else if (f->key == UI_TEXT_ALIGN) {
			value.num = align[f->number];
		} else if (f->unit == UI_RGB) {
			value.color = lv_color_hex(f->number);
		}
		put(obj, style, f->key, value);
	}
	return true;
}

/* A style a string When attaches, while the text of its subject is equals */
struct text_when {
	const lv_style_t *style;
	lv_style_selector_t selector;
	char equals[];
};

static void text_changed(lv_observer_t *observer, lv_subject_t *subject)
{
	const struct text_when *w = lv_observer_get_user_data(observer);

	lv_obj_set_style_enabled(lv_observer_get_target_obj(observer), w->style, w->selector,
				 strcmp(lv_subject_get_string(subject), w->equals) == 0);
}

/*
 * lv_obj_bind_style() for a string subject, which LVGL binds to integers only: the style is
 * added, and enabled while the subject's text equals equals, which is copied. The observer goes
 * with obj or the subject, whichever goes first, and the copy with obj.
 */
static bool bind_text_style(lv_obj_t *obj, const lv_style_t *style, lv_style_selector_t selector,
			    lv_subject_t *subject, const char *equals)
{
	size_t n = strlen(equals) + 1;
	struct text_when *w = lv_malloc(sizeof(*w) + n);

	if (!w)
		return false;
	w->style = style;
	w->selector = selector;
	memcpy(w->equals, equals, n);
	if (!lv_obj_add_event_cb(obj, lv_event_free_user_data_cb, LV_EVENT_DELETE, w)) {
		lv_free(w);
		return false;
	}
	lv_obj_add_style(obj, style, selector);
	return lv_subject_add_observer_obj(subject, text_changed, obj, w) != NULL;
}

/* A reason to hide an element: one of its Whens with hidden="true", and whether it matches */
struct hide_when {
	struct hide_when *next;
	bool match;
	int32_t number;
	char text[];
};

/* The element goes, and all its reasons with it */
static void hides_deleted(lv_event_t *event)
{
	struct hide_when *next, *w = lv_event_get_user_data(event);

	for (; w; w = next) {
		next = w->next;
		lv_free(w);
	}
}

/* The first reason of an element, which the others follow, or NULL */
static struct hide_when *hides_of(lv_obj_t *obj)
{
	for (uint32_t i = 0; i < lv_obj_get_event_count(obj); i++) {
		lv_event_dsc_t *event = lv_obj_get_event_dsc(obj, i);

		if (lv_event_dsc_get_cb(event) == hides_deleted)
			return lv_event_dsc_get_user_data(event);
	}
	return NULL;
}

/* What a finger is on, among an element and all it holds */
static lv_obj_tree_walk_res_t find_pressed(lv_obj_t *obj, void *user)
{
	if (!lv_obj_has_state(obj, LV_STATE_PRESSED))
		return LV_OBJ_TREE_WALK_NEXT;
	*(bool *)user = true;
	return LV_OBJ_TREE_WALK_END;
}

/* An element goes from under a finger, whose tap it would still get as the finger lets go: the
 * press is over, and the finger does nothing more until it comes again */
static void end_press(lv_obj_t *obj)
{
	bool pressed = false;

	lv_obj_tree_walk(obj, find_pressed, &pressed);
	for (lv_indev_t *i = lv_indev_get_next(NULL); pressed && i; i = lv_indev_get_next(i)) {
		if (lv_indev_get_type(i) != LV_INDEV_TYPE_POINTER ||
		    lv_indev_get_state(i) != LV_INDEV_STATE_PRESSED)
			continue;
		lv_indev_reset(i, NULL);
		lv_indev_wait_release(i);
	}
}

static void hide_changed(lv_observer_t *observer, lv_subject_t *subject)
{
	struct hide_when *w = lv_observer_get_user_data(observer);
	lv_obj_t *obj = lv_observer_get_target_obj(observer);
	bool hidden = false;

	w->match = subject->type == LV_SUBJECT_TYPE_STRING ?
			   strcmp(lv_subject_get_string(subject), w->text) == 0 :
			   lv_subject_get_int(subject) == w->number;
	for (w = hides_of(obj); w; w = w->next)
		hidden |= w->match;
	if (lv_obj_is_hidden(obj) == hidden)
		return;
	if (hidden)
		end_press(obj);
	lv_obj_set_hidden(obj, hidden);
}

/*
 * Hide the element while any of its Whens with hidden="true" matches. LVGL's own bindings of a
 * flag each set and clear it for themselves, so two on one element would undo each other.
 */
static bool bind_hidden(lv_obj_t *obj, lv_subject_t *subject, const struct ui_field *equals)
{
	size_t n = strlen(equals->text) + 1;
	struct hide_when *w = lv_malloc_zeroed(sizeof(*w) + n), *first = hides_of(obj);

	if (!w)
		return false;
	w->number = equals->number;
	memcpy(w->text, equals->text, n);
	if (first) {
		w->next = first->next;
		first->next = w;
	} else if (!lv_obj_add_event_cb(obj, hides_deleted, LV_EVENT_DELETE, w)) {
		lv_free(w);
		return false;
	}
	return lv_subject_add_observer_obj(subject, hide_changed, obj, w) != NULL;
}

/*
 * The subject of a When, and its value: an integer subject takes an integer equals, a string
 * subject (a DC_STR field) any text, compared as text (ui-format.md). The reader keeps equals
 * as text where it is no integer, as it cannot know the field; an integer subject rejects it
 * here, and fails the build at the When's line.
 */
static lv_subject_t *when_subject(const struct page_plan *plan, const struct ui_node *node)
{
	lv_subject_t *subject = loader_subject_find(plan_name(plan), ui_text(node, UI_BIND));
	const struct ui_field *equals = ui_field(node, UI_EQUALS);

	if (!subject)
		return NULL;
	if (subject->type == LV_SUBJECT_TYPE_STRING)
		return subject;
	if (subject->type == LV_SUBJECT_TYPE_INT && equals->unit == UI_INTEGER)
		return subject;
	if (subject->type == LV_SUBJECT_TYPE_INT)
		LOG_ERR("%s line %u: %s is an integer, equals \"%s\" is not", plan_name(plan),
			node->line, ui_text(node, UI_BIND), equals->text);
	return NULL;
}

bool plan_styles(const struct page_plan *plan, const struct ui_node *node, lv_obj_t *obj)
{
	const char *list = ui_text(node, UI_STYLES);
	const struct ui_field *equals = ui_field(node, UI_EQUALS);
	lv_subject_t *subject = NULL;

	if (node->kind == UI_WHEN) {
		subject = when_subject(plan, node);
		if (!subject)
			return false;
		if (ui_field(node, UI_HIDDEN))
			return bind_hidden(obj, subject, equals);
	}
	while (list && *list) {
		const struct page_style *style = next_style(plan, &list);

		if (!style)
			return false;
		/* A When's Style with a pressed color is the element's look, too */
		if (subject && !lv_style_is_empty(&style->state[PRESSED]))
			lv_obj_remove_event_cb(obj, press_look);
		for (size_t i = 0; i < PAGE_STATES; i++) {
			const lv_style_t *state = &style->state[i];

			if (lv_style_is_empty(state))
				continue;
			if (!subject)
				lv_obj_add_style(obj, state, states[i]);
			else if (subject->type == LV_SUBJECT_TYPE_STRING ?
					 !bind_text_style(obj, state, states[i], subject,
							  equals->text) :
					 !lv_obj_bind_style(obj, state, states[i], subject,
							    equals->number))
				return false;
		}
	}
	return true;
}
