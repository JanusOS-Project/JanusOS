// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Asynchronous face/watchface_set state machine: stages uncached face assets on
 * the resource worker and validates untried faces one view_step() per GUI turn
 * before committing the change. GUI thread only.
 */
#include "watchface/catalog.h"
#include "watchface/check.h"
#include "watchface/watchface.h"

#include "bind/bind.h"
#include "gui/face.h"
#include "gui/gui.h"
#include "gui/preload.h"

#include "datacenter/topics/face.h"

#include <string.h>

/* The fields of a face/watchface_set's mask */
#define SET_FIELDS ((1u << (DC_FACE_WATCHFACE_SLOT3 + 1)) - 1)

enum set_phase {
	SET_IDLE,
	SET_PRELOAD,
	SET_BUILD,
};

/*
 * The datacenter owns arguments through dc_reply(). Serialize changes so a
 * later slot edit cannot accidentally apply to the previous face.
 */
static struct {
	enum set_phase phase;
	dc_call_t call;
	const struct dc_face_watchface_set *args;
	struct face_build job;
	lv_obj_t *scr;
	int xml_owner;
	int txt_owner;
} pending_set;

const void *watchface_apply_txt_owner(const char *name)
{
	if (pending_set.args && strcmp(pending_set.args->v.name, name) == 0 &&
	    gui_preload_data(&pending_set.txt_owner, NULL))
		return &pending_set.txt_owner;
	return NULL;
}

/* The values a face/watchface_set marks, over r */
static void set_record(struct face_record *r, const struct dc_face_watchface_set *a)
{
	const uint8_t opt[WF_MAX_OPTIONS] = { a->v.opt0, a->v.opt1, a->v.opt2, a->v.opt3 };
	const uint8_t slot[WF_MAX_SLOTS] = { a->v.slot0, a->v.slot1, a->v.slot2, a->v.slot3 };

	for (size_t i = 0; i < WF_MAX_OPTIONS; i++) {
		if (a->mask & (1u << (DC_FACE_WATCHFACE_OPT0 + i)))
			r->opt[i] = opt[i];
	}
	for (size_t i = 0; i < WF_MAX_SLOTS; i++) {
		if (a->mask & (1u << (DC_FACE_WATCHFACE_SLOT0 + i)))
			r->slot[i] = slot[i];
	}
}

/*
 * Commit a validated or already-tried face/watchface_set: update its record,
 * refresh subjects and bindings, and switch to it when it is not the current
 * face.
 */
static int apply_commit(const struct dc_face_watchface_set *a)
{
	bool named = a->mask & (1u << DC_FACE_WATCHFACE_NAME);
	char name[WF_NAME_LEN];
	struct face_record r;
	int k;

	lv_snprintf(name, sizeof(name), "%s", named ? a->v.name : gui_face_current());
	k = watchface_register(name);
	if (k < 0)
		return DC_EINVAL;
	watchface_store_get(name, &r);
	set_record(&r, a);
	watchface_store_put(name, &r);
	watchface_set_subjects(k);
	bind_sync();
	if (k != watchface_cur())
		watchface_switch_to(k);
	else
		watchface_publish();
	return DC_OK;
}

static void cleanup_set(void)
{
	gui_cancel(&pending_set);
	if (pending_set.job.view)
		watchface_check_finish(&pending_set.job);
	if (pending_set.scr) {
		lv_obj_delete(pending_set.scr);
		pending_set.scr = NULL;
	}
	gui_preload_release(&pending_set.txt_owner);
	gui_preload_release(&pending_set.xml_owner);
	pending_set.call = NULL;
	pending_set.args = NULL;
	pending_set.phase = SET_IDLE;
}

static void complete_set(int status)
{
	dc_call_t call = pending_set.call;

	cleanup_set();
	if (call)
		dc_reply(call, status, NULL);
}

static void step_set(void *owner)
{
	const struct dc_face_watchface_set *a = pending_set.args;
	enum gui_load status, txt;
	bool txt_ok = true;
	int rc;

	LV_UNUSED(owner);
	if (pending_set.phase == SET_PRELOAD) {
		if (watchface_find(a->v.name) < 0) {
			status = watchface_preload_xml(&pending_set.xml_owner, a->v.name);
			txt = catalog_meta(a->v.name) ?
				      GUI_READY :
				      watchface_preload_txt(&pending_set.txt_owner, a->v.name);
			if (status == GUI_LOADING || txt == GUI_LOADING) {
				if (gui_schedule(step_set, &pending_set, true) != 0)
					complete_set(DC_EBUSY);
				return;
			}
			if (status != GUI_READY || txt != GUI_READY) {
				complete_set(DC_EINVAL);
				return;
			}
		}
		if (watchface_tried(a->v.name)) {
			rc = apply_commit(a);
			complete_set(rc);
			return;
		}
		/* Foreground set wins over background validation. */
		if (watchface_check_active())
			gui_face_check_cancel();
		pending_set.scr = lv_obj_create(NULL);
		if (!pending_set.scr) {
			complete_set(DC_EBUSY);
			return;
		}
		rc = watchface_check_begin(&pending_set.job, pending_set.scr, a->v.name, &txt_ok);
		if (rc < 0) {
			if (rc == -1) {
				watchface_judge(a->v.name, false, txt_ok);
				complete_set(DC_EINVAL);
			} else {
				complete_set(DC_EBUSY);
			}
			return;
		}
		pending_set.phase = SET_BUILD;
		if (gui_schedule(step_set, &pending_set, true) != 0)
			complete_set(DC_EBUSY);
		return;
	}

	rc = watchface_check_step(&pending_set.job);
	if (rc == 0) {
		if (gui_schedule(step_set, &pending_set, true) != 0)
			complete_set(DC_EBUSY);
		return;
	}
	watchface_check_finish(&pending_set.job);
	lv_obj_delete(pending_set.scr);
	pending_set.scr = NULL;
	watchface_judge(a->v.name, rc > 0, true);
	if (rc < 0) {
		complete_set(DC_EINVAL);
		return;
	}
	rc = apply_commit(a);
	complete_set(rc);
}

static void on_set(dc_call_t call, const void *args, void *user)
{
	const struct dc_face_watchface_set *a = args;
	bool named = a->mask & (1u << DC_FACE_WATCHFACE_NAME);

	LV_UNUSED(user);
	if (a->mask == 0 || (a->mask & ~SET_FIELDS) || watchface_cur() < 0 ||
	    (named && (a->v.name[0] == '\0' || memchr(a->v.name, '\0', sizeof(a->v.name)) == NULL ||
		       watchface_left_out(a->v.name)))) {
		dc_reply(call, DC_EINVAL, NULL);
		return;
	}
	if (pending_set.call) {
		dc_reply(call, DC_EBUSY, NULL);
	} else if (named && (watchface_find(a->v.name) < 0 || !watchface_tried(a->v.name))) {
		pending_set.phase = SET_PRELOAD;
		pending_set.call = call;
		pending_set.args = a;
		step_set(&pending_set);
	} else {
		dc_reply(call, apply_commit(a), NULL);
	}
}

int watchface_apply_init(void)
{
	if (dc_command_handle(&dc_face_watchface_set, gui_dc_exec(), on_set, NULL) != DC_OK)
		return -1;
	return 0;
}
