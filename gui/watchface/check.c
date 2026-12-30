// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Incremental watch face validation: stages each untried catalog face's
 * face.xml and advances one view_step() per GUI turn on a temporary off-screen
 * parent, discarding the tree with view_end(..., false) on completion, failure
 * or cancellation. Never alters the visible face's language context, clock or
 * subjects.
 */
#include "watchface/check.h"

#include "bind/bind.h"
#include "gui/face.h"
#include "gui/preload.h"
#include "watchface/catalog.h"

#include <string.h>

enum check_phase {
	CHECK_IDLE,
	CHECK_PRELOAD,
	CHECK_BUILD,
};

/*
 * Active validation state. s_scr is a detached off-screen parent owned here
 * until abort_active() deletes it after watchface_check_finish() tears down
 * the partial widget tree. s_xml_owner holds the face.xml stage lease until
 * the build finishes or is cancelled.
 */
static enum check_phase s_phase;
static char s_name[WF_NAME_LEN];
static struct face_build s_job;
static lv_obj_t *s_scr;
static int s_xml_owner;
static int s_checked;
static bool s_all_tried;

static void abort_active(void)
{
	if (s_job.view)
		watchface_check_finish(&s_job);
	if (s_scr) {
		lv_obj_delete(s_scr);
		s_scr = NULL;
	}
	gui_preload_release(&s_xml_owner);
	s_name[0] = '\0';
	s_phase = CHECK_IDLE;
}

bool watchface_check_active(void)
{
	return s_phase != CHECK_IDLE;
}

void gui_face_check_cancel(void)
{
	abort_active();
	catalog_cancel();
	s_checked = 0;
}

static int stop_pass(void)
{
	int n = s_checked;

	gui_face_check_cancel();
	return n;
}

/* Record the verdict for the currently active face and yield for the next turn. */
static int finish_verdict(bool ok, bool txt)
{
	char name[WF_NAME_LEN];

	lv_snprintf(name, sizeof(name), "%s", s_name);
	abort_active();
	bind_sync();
	if (!watchface_judge(name, ok, txt))
		return stop_pass();
	s_checked += txt;
	return -1;
}

/* Pick the next untried catalog face, or complete the pass if none remain. */
static int pick_next(void)
{
	size_t count = catalog_count();
	bool all = true;

	for (size_t i = 0; i < count; i++) {
		const char *name = catalog_at(i)->name;

		if (watchface_tried(name))
			continue;
		if (watchface_skip_for_boot(name)) {
			all = false;
			continue;
		}
		if (!watchface_has_component(name)) {
			all = false;
			break;
		}
		lv_snprintf(s_name, sizeof(s_name), "%s", name);
		s_phase = CHECK_PRELOAD;
		return 1;
	}
	s_all_tried = all && catalog_current();
	return 0;
}

int gui_face_check(void)
{
	char path[WF_PATH_LEN];
	enum gui_load state;
	bool txt = true;
	int rc;

	if (s_all_tried) {
		gui_face_check_cancel();
		return 0;
	}
	/* A language or resource revision change invalidates the catalog snapshot;
	 * drop any in-flight build without judging it and reload the catalog first. */
	if (s_phase != CHECK_IDLE && !catalog_current())
		abort_active();

	if (s_phase == CHECK_IDLE) {
		if (catalog_load() < 0)
			return -1;
		if (!catalog_ready()) {
			gui_face_check_cancel();
			return 0;
		}
		if (!pick_next())
			return stop_pass();
	}

	if (s_phase == CHECK_PRELOAD) {
		lv_snprintf(path, sizeof(path), "S:faces/%s/face.xml", s_name);
		state = gui_preload(&s_xml_owner, path);
		if (state == GUI_LOADING)
			return -1;
		if (state == GUI_LOAD_FAILED) {
			/* No worker slot available: retry later without marking broken. */
			if (!gui_preload_error(&s_xml_owner, NULL))
				return stop_pass();
			return finish_verdict(false, true);
		}
		s_scr = lv_obj_create(NULL);
		if (!s_scr)
			return stop_pass();
		rc = watchface_check_begin(&s_job, s_scr, s_name, &txt);
		if (rc == -2)
			return stop_pass();
		if (rc < 0)
			return finish_verdict(false, txt);
		s_phase = CHECK_BUILD;
		return -1;
	}

	rc = watchface_check_step(&s_job);
	if (rc == 0)
		return -1;
	return finish_verdict(rc > 0, true);
}
