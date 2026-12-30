// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * A click on a widget with a page attribute asks for the page named x, and one on a control with
 * close="true" asks to close the page it is in. The gui does not know what x is, nor which page a
 * control is in or what is under it; it hands the widget, and the name, to the one function
 * registered with gui_on_page_open() or gui_on_page_close(), which does. A press on the widget is
 * told as well, and its end without a click, to the one registered with gui_on_page_press().
 */
#include "gui/gui.h"
#include "loader/loader.h"
#include "loader/plan.h"

static gui_page_open_cb s_cb;
static gui_page_press_cb s_press;
static gui_page_close_cb s_close;

void gui_on_page_open(gui_page_open_cb cb)
{
	s_cb = cb;
}

void gui_on_page_press(gui_page_press_cb cb)
{
	s_press = cb;
}

void gui_on_page_close(gui_page_close_cb cb)
{
	s_close = cb;
}

/* On the gui thread, as LVGL sends the widget the click; the name is freed with the widget */
static void clicked(lv_event_t *e)
{
	if (s_cb != NULL)
		s_cb(lv_event_get_current_target(e), lv_event_get_user_data(e));
}

/* On the gui thread. LVGL tells a release before the click it makes of it, and makes none of one
 * that ends a scroll */
static void pressed(lv_event_t *e)
{
	const char *page = NULL;

	switch (lv_event_get_code(e)) {
	case LV_EVENT_PRESSED:
		page = lv_event_get_user_data(e);
		break;
	case LV_EVENT_RELEASED:
		if (!lv_indev_get_scroll_obj(lv_event_get_indev(e)))
			return;
		break;
	case LV_EVENT_PRESS_LOST:
	case LV_EVENT_INDEV_RESET:
	case LV_EVENT_DELETE:
		break;
	default:
		return;
	}
	if (s_press != NULL)
		s_press(lv_event_get_current_target(e), page);
}

/* On the gui thread, as LVGL sends the control the click, after the control's own actions */
static void close_clicked(lv_event_t *e)
{
	if (s_close != NULL)
		s_close(lv_event_get_current_target(e));
}

bool plan_navigate(lv_obj_t *obj, const char *page)
{
	/* Immutable plan strings live until the last view is deleted. */
	return !page || (lv_obj_add_event_cb(obj, clicked, LV_EVENT_CLICKED, (void *)page) &&
			 lv_obj_add_event_cb(obj, pressed, LV_EVENT_ALL, (void *)page));
}

bool plan_close(lv_obj_t *obj, const struct ui_field *close)
{
	return !close || !close->number ||
	       lv_obj_add_event_cb(obj, close_clicked, LV_EVENT_CLICKED, NULL) != NULL;
}
