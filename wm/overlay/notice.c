// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The system notice (notice.h): a component of the system's, S:system/notice.xml, built on LVGL's
 * top layer once the resource worker has staged it, its label bound to the text through the text
 * path, so that it is drawn by the fonts of the language in use, and removed by an LVGL timer.
 * Staged for each notice and released with it: between notices it holds nothing.
 */

#include "notice.h"

#include "datacenter/topics/system.h"
#include "gui/gui.h"
#include "gui/preload.h"
#include "gui/text.h"
#include "osal/log.h"

#include <string.h>

LOG_MODULE_DECLARE(wm, CONFIG_JANUS_WM_LOG_LEVEL);

#define NOTICE_XML "S:system/notice.xml"
/* What the screen leaves on either side of the line, its pill's padding included, in pixels */
#define NOTICE_MARGIN 56

/* The notice shown, on the top layer, or NULL; its address is also the staging request's and the
 * scheduled step's owner */
static lv_obj_t *s_view;
/* Removes the notice shown, NOTICE_MS after it was shown or replaced */
static lv_timer_t *s_timer;
/* The text of the notice shown or waiting for its page */
static char s_text[NOTICE_TEXT];
/* A notice waits for its page to be staged */
static bool s_waiting;

static bool screen_on(void)
{
	struct dc_system_screen screen;

	return dc_read(&dc_system_screen, &screen, sizeof(screen)) == DC_OK &&
	       screen.state == DC_SCREEN_ON;
}

void notice_hide(void)
{
	s_waiting = false;
	gui_cancel(&s_view);
	if (s_timer != NULL) {
		lv_timer_delete(s_timer);
		s_timer = NULL;
	}
	if (s_view != NULL) {
		lv_obj_delete(s_view);
		s_view = NULL;
		LOG_INF("notice: gone");
	}
	gui_component_release("notice");
	gui_preload_release(&s_view);
}

static void expire(lv_timer_t *timer)
{
	(void)timer;
	notice_hide();
}

/* Nothing of the notice takes a press, whatever its page says: a tap goes to what is under it */
static lv_obj_tree_walk_res_t untouchable(lv_obj_t *obj, void *user)
{
	(void)user;
	lv_obj_set_clickable(obj, false);
	return LV_OBJ_TREE_WALK_NEXT;
}

/* The text, in the notice shown, for NOTICE_MS from now */
static int show_text(void)
{
	lv_obj_t *label = lv_obj_find_by_name(s_view, "text");

	if (label == NULL || !lv_obj_has_class(label, &lv_label_class) ||
	    gui_text_bind(label, s_text) != 0)
		return -1;
	lv_timer_reset(s_timer);
	LOG_INF("notice: %s", s_text);
	return 0;
}

/* Build the notice from its staged page, its text in one line: as wide as the text, up to what
 * the screen leaves, the rest cut off. -1 leaves what was made for notice_hide() */
static int present(void)
{
	lv_obj_t *label;
	int32_t width = lv_display_get_horizontal_resolution(lv_display_get_default());

	if (gui_component_register("notice", NOTICE_XML) != 0)
		return -1;
	s_view = gui_component_create(lv_layer_top(), "notice");
	if (s_view == NULL)
		return -1;
	lv_obj_tree_walk(s_view, untouchable, NULL);
	label = lv_obj_find_by_name(s_view, "text");
	if (label == NULL || !lv_obj_has_class(label, &lv_label_class))
		return -1;
	lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_CLIP);
	lv_obj_set_style_max_width(label, LV_MAX(width - 2 * NOTICE_MARGIN, 0), 0);
	s_timer = lv_timer_create(expire, NOTICE_MS, NULL);
	if (s_timer == NULL)
		return -1;
	return show_text();
}

/* A step of the GUI's while the page is staged; then the notice is shown */
static void prepare(void *unused)
{
	enum gui_load rc;

	(void)unused;
	if (!s_waiting)
		return;
	rc = gui_preload(&s_view, NOTICE_XML);
	if (rc == GUI_LOADING && gui_schedule(prepare, &s_view, true) == 0)
		return;
	if (rc == GUI_READY) {
		s_waiting = false;
		if (present() == 0)
			return;
	}
	LOG_WRN("notice: unavailable");
	notice_hide();
}

int notice_show(const char *text)
{
	if (text == NULL || *text == '\0' || strlen(text) >= sizeof(s_text) || !screen_on())
		return -1;
	strcpy(s_text, text);
	/* A text the notice shown cannot take, a template that does not compile, ends it */
	if (s_view != NULL) {
		if (show_text() == 0)
			return 0;
		LOG_WRN("notice: cannot show %s", s_text);
		notice_hide();
		return -1;
	}
	if (!s_waiting) {
		s_waiting = true;
		prepare(NULL);
	}
	return 0;
}

/* The screen off: the notice goes, shown or waiting */
static void screen_changed(const struct dc_topic *topic, const void *payload, void *user)
{
	const struct dc_system_screen *screen = payload;

	(void)topic;
	(void)user;
	if (screen->state != DC_SCREEN_ON)
		notice_hide();
}

void notice_start(void)
{
	static bool started;

	if (started)
		return;
	started = dc_subscribe(&dc_system_screen, gui_dc_exec(), screen_changed, NULL) != NULL;
	if (!started)
		LOG_WRN("notice: cannot follow the screen");
}
