// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Build views from Janus documents and count the renderer's warnings while they build.
 */
#include "trace/ui.h"
#include "loader/loader.h"
#include "loader/view.h"
#include "loader/plan.h"
#include "resources/path.h"
#include "zephyr/preload.h"

#include "osal/log.h"

#include <string.h>

LOG_MODULE_DECLARE(gui, CONFIG_JANUS_GUI_LOG_LEVEL);

#if !LV_USE_OBSERVER || !LV_USE_OBJ_NAME || !LV_USE_LOG
#error "the gui needs LV_USE_OBSERVER, LV_USE_OBJ_NAME and LV_USE_LOG"
#endif

static bool s_capturing;
static int s_warnings;
/* A face ahead of another in a view is looking for a glyph: a miss is no error, the next
 * face may have it */
static bool s_quiet;

static void log_print(lv_log_level_t level, const char *buf)
{
	if (s_quiet)
		return;
	if (s_capturing && level >= LV_LOG_LEVEL_WARN)
		s_warnings++;
	size_t len = strlen(buf);

	/* LVGL ends its lines with a newline already */
	if (len > 0 && buf[len - 1] == '\n')
		len--;
	if (level == LV_LOG_LEVEL_ERROR)
		LOG_ERR("lvgl: %.*s", (int)len, buf);
	else if (level == LV_LOG_LEVEL_WARN)
		LOG_WRN("lvgl: %.*s", (int)len, buf);
	else
		LOG_INF("lvgl: %.*s", (int)len, buf);
}

void loader_log_quiet(bool quiet)
{
	s_quiet = quiet;
}

void loader_capture_begin(void)
{
	s_warnings = 0;
	s_capturing = true;
}

int loader_capture_end(void)
{
	s_capturing = false;
	return s_warnings;
}

void loader_init(void)
{
	lv_log_register_print_cb(log_print);
}

void loader_component_drop(const char *name)
{
	plan_drop(name);
	loader_app_events_drop(name);
}

int loader_component(const char *name, const char *path)
{
	struct staged_file *lease;
	const struct ui_document *doc;

	loader_component_drop(name);
	if (strncmp(path, "S:", 2))
		return -1;
	doc = stage_document(path + 2, resource_revision(), &lease);
	return doc ? plan_register(name, path, doc, lease) : -1;
}

int loader_subject(const char *component, const char *name, lv_subject_t *subject)
{
	struct page_plan *plan = component ? plan_find(component) : NULL;

	return component && !plan ? -1 : plan_subject(plan, name, subject);
}

lv_subject_t *loader_subject_find(const char *component, const char *name)
{
	lv_subject_t *subject = component ? plan_lookup(plan_find(component), name) : NULL;

	return subject ? subject : plan_lookup(NULL, name);
}

lv_obj_t *loader_create(lv_obj_t *parent, const char *name)
{
	struct view_builder *b;
	lv_obj_t *obj;
	int warnings;
	int rc;
	uint32_t start;

	loader_capture_begin();
	start = ui_trace_begin();
	b = view_begin(parent, name);
	do {
		rc = view_step(b);
	} while (!rc);
	obj = view_end(b, rc > 0);
	ui_trace_end(UI_CREATE, start, obj != NULL);
	warnings = loader_capture_end();
	if (obj != NULL && warnings == 0)
		return obj;
	LOG_INF("loader: %s does not build, %d warning(s)", name, warnings);
	if (obj != NULL)
		lv_obj_delete(obj);
	return NULL;
}
