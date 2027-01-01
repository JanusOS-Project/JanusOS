// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The signs over the face (signs.h): a component of the system's like the notice, but there for as
 * long as the face's page. Its elements bind to the topics themselves. Nothing here runs once it is
 * built, and nothing is drawn before one of those topics changes a sign.
 */
#include "signs.h"

#include "gui/gui.h"
#include "gui/preload.h"
#include "gui/still.h"
#include "osal/log.h"

LOG_MODULE_DECLARE(wm, CONFIG_JANUS_WM_LOG_LEVEL);

#define SIGNS_XML "S:system/signs.xml"

/* Where they go, and they themselves, NULL until they are built. The address of the first is the
 * owner of the step and of the page's files */
static lv_obj_t *s_view, *s_signs;

static void prepare(void *unused)
{
	enum gui_load rc = gui_preload(&s_view, SIGNS_XML);

	(void)unused;
	if (rc == GUI_LOADING && gui_schedule(prepare, &s_view, false) == 0)
		return;
	if (rc == GUI_READY && gui_component_register("signs", SIGNS_XML) == 0) {
		gui_still_changed(s_view);
		s_signs = gui_component_create(s_view, "signs");
	}
	if (s_signs == NULL)
		LOG_WRN("face: no signs over it");
	gui_preload_release(&s_view);
}

void signs_show(lv_obj_t *view)
{
	s_view = view;
	if (gui_schedule(prepare, &s_view, false) != 0)
		LOG_WRN("face: no signs over it");
}

void signs_drop(void)
{
	if (s_view == NULL)
		return;
	gui_cancel(&s_view);
	gui_preload_release(&s_view);
	if (s_signs != NULL) {
		lv_obj_delete(s_signs);
		gui_component_release("signs");
	}
	s_view = s_signs = NULL;
}

void signs_raise(void)
{
	if (s_signs != NULL)
		lv_obj_move_foreground(s_signs);
}
