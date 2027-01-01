/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * GUI ownership of a single staged Janus document and its named resources.
 */
#ifndef GUI_LOADER_PLAN_H
#define GUI_LOADER_PLAN_H

#include "loader/source/ui.h"
#include "lvgl.h"

/* The states a page's presentation attributes paint: normal, pressed, checked, disabled and
 * the active crown target (paint.c) */
#define PAGE_STATES 5
struct page_style {
	lv_style_t state[PAGE_STATES];
};

/* What a text style gives an element: its font view, with the style's minimum line pitch and
 * its letter spacing in pixels, 0 where the style sets none. */
struct plan_text_style {
	const lv_font_t *view;
	int32_t line_height, letter_spacing;
};
struct page_plan;
struct staged_file;

struct page_plan *plan_find(const char *name);
int plan_register(const char *name, const char *path, const struct ui_document *doc,
		  struct staged_file *lease);
void plan_drop(const char *name);
struct page_plan *plan_child(const struct page_plan *plan, const struct ui_node *node);
int plan_subject(struct page_plan *plan, const char *name, lv_subject_t *subject);
lv_subject_t *plan_lookup(struct page_plan *plan, const char *name);
/* What an element takes a subject for */
enum plan_take {
	/* An integer or a flag */
	PLAN_NUMBER,
	/* A value to be written, in whatever subject but a series */
	PLAN_TEXT,
	/* A row of numbers (bind_series()) */
	PLAN_SERIES,
};
/*
 * The subject that an attribute of the element names, in the component first and then of the
 * system. NULL, with an error that says so at the element's line, for a name that nobody has or a
 * subject the element does not take, and NULL without the attribute.
 */
lv_subject_t *plan_bound(const struct page_plan *plan, const struct ui_node *node, enum ui_key key,
			 enum plan_take take);
const char *plan_name(const struct page_plan *plan);
const struct ui_document *plan_source(const struct page_plan *plan);

/*
 * Prepare the next resource, a step at a time: each font's faces, then its view, then each
 * style. Once ready, all subsequent builders share them. A font is a view of shared faces
 * (loader/fonts.h) that the plan releases when it goes, made of the files of a list the
 * resource worker resolved for the page (stage_fonts()), by id for a <Font> and by name for a
 * text style.
 */
int plan_prepare(struct page_plan *plan);
/* The view of font="name": a <Font>'s, or a built-in Montserrat's. NULL for any other name:
 * a text style of that name is a list of another kind. */
const lv_font_t *plan_font(const struct page_plan *plan, const char *name);
/* The plan's text style of name, for textStyle="name", in *style. False when the plan has no
 * text style list of that name: a <Font> of the name is a list of another kind. */
bool plan_text_style(const struct page_plan *plan, const char *name, struct plan_text_style *style);
/*
 * Set a text style on an element, as its local properties, or on the one style given: its
 * font, and both spacings, 0 where the style has none, so that text under a style never
 * inherits a spacing. The line spacing is what the style's minimum line pitch adds over its
 * view's line height, never less than 0.
 */
void plan_set_text_style(lv_obj_t *obj, lv_style_t *style, const struct plan_text_style *text);
/*
 * Give the root of a page's own tree its default text style, body, as a style added before
 * any other style or property of the root (loader/view.c): a Style the root names, and the
 * root's own properties, win over it. Nothing for a root naming a text style or a font, or for
 * the root of a Use's component, which inherits from where it is used.
 */
void plan_default_text(const struct page_plan *plan, const struct ui_node *root, lv_obj_t *obj);
const struct page_style *plan_style(const struct page_plan *plan, const char *name);

bool plan_paint(const struct page_plan *plan, const struct ui_node *n, lv_obj_t *obj,
		struct page_style *style);
bool plan_styles(const struct page_plan *plan, const struct ui_node *node, lv_obj_t *obj);

/*
 * Have an element that takes taps, as its node says, show a finger on it (loader/press.h): smaller
 * by its pressedScale, or else darkened with all it holds. The latter not one with a pressed color,
 * its own or a Style's, a When's among them, nor a Button, which the theme has a look for, nor a
 * Picker or a Slider. False without memory.
 */
bool plan_press_look(const struct page_plan *plan, const struct ui_node *node, lv_obj_t *obj);
lv_obj_t *plan_widget(const char *tag, lv_obj_t *parent);
bool plan_apply_widget(const struct ui_node *node, lv_obj_t *obj, const char *component);
bool plan_events(const struct ui_node *node, lv_obj_t *obj, const char *component);
bool plan_navigate(lv_obj_t *obj, const char *page);
/*
 * Make a click on obj ask the function gui_on_page_close() registered to close obj's page, for
 * close="true"; nothing for an absent or false close. LVGL calls an object's callbacks for an
 * event in the order they were added, so call it after plan_events(): the click's actions are
 * then published before the close is asked for. False without memory for the callback.
 */
bool plan_close(lv_obj_t *obj, const struct ui_field *close);

/**
 * @brief Read the value a Picker shows, as its onChange carries it.
 *
 * An options Picker's value is the index of its option; a range Picker's (min and max,
 * docs/architecture/input.md) is the number of the value its option stands for. A wrapping
 * Picker, which the roller shows through repeated pages, gives the same either way.
 *
 * @param obj A Picker the loader built.
 * @param value Set to the value shown. Untouched for any other object.
 *
 * @return True for a Picker, false for any other object.
 */
bool plan_picker_value(lv_obj_t *obj, int32_t *value);
lv_obj_t *plan_control(const struct page_plan *plan, const struct ui_node *node, lv_obj_t *parent);
bool plan_apply(const struct page_plan *plan, const struct ui_node *node, lv_obj_t *obj);

/**
 * @brief Keep LVGL from giving the focused state to an object of a tree the loader built, or
 * to any object under it, when a press lands on it.
 *
 * The loader owns that state in its trees: a crown target has it as gui/crown.h says, and
 * nothing else does. Call it once the object is built and its properties applied.
 *
 * @param obj The object; its children, which widgets make for themselves, are included.
 */
void plan_unfocusable(lv_obj_t *obj);

#endif /* GUI_LOADER_PLAN_H */
