// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Watch faces: finding the face in use in /sys/faces/, reading its face.txt, registering its
 * face.xml as a component, and the subjects of its options and slots.
 *
 * Options and data slots reach the face as subjects: face.opt<i> holds the value chosen for
 * option i, face.slot<i> the thing slot i shows (complication.c), both from the face's record
 * (store.c) and checked against face.txt. Which face is in use and the records are the engine's
 * own: kept in the storage subsystem, published as face/watchface and changed through
 * face/watchface_set or the picker.
 *
 * face.txt:
 *
 *   name = Modular               the title; name.zh = ... for a language (the picker's)
 *   order = 1                    where the picker lists it, lowest first
 *   [option.0]
 *   name = @face.opt.color       a template, like the values
 *   values = @color.orange, @color.red
 *   colors = 0xFF9F0A, 0xFF375F  a colour option: the editor shows a dot of each
 *   [slot.0]
 *   name = @face.slot.left
 *   default = date               a thing of complication.c, shown until another is chosen
 *   things = date, hr, none      what the slot may show; every thing if left out
 *   [thing.battery]              how this face shows a thing
 *   color = 0x30D158             the colour of color="thing", white if left out
 *   color.below.20 = 0xFFD60A    below 20, of a thing with a ring; the lowest band it is below
 *   color.charging = 0x30D158    the battery's while it charges, over any band
 *
 * A face whose face.txt is missing or wrong, or whose face.xml does not load or build without
 * a warning, is not used: the default face is, and if that one fails too there is no face. Which
 * faces build is remembered, once each is tried, and those that do not are left out of the list
 * of faces.
 *
 * Each face is registered as a component of its own, up to WF_FACES at once: the face in use;
 * a new one while the old is still on screen, the old let go of once the last face built from it
 * is deleted; the one registered ahead; and those the picker shows live beside it. Each has its
 * own subjects for its options and slots, in its component's scope, and its elements take its
 * own colours, so that faces of several of them show at once, each as itself, with its own
 * options and slots. The words of the text's packs are the face in use's, but for a moment while
 * a picture of another face is drawn.
 *
 * All of it runs on the gui thread.
 */
#include "gui/measure.h"
#include "watchface/catalog.h"
#include "watchface/check.h"
#include "watchface/watchface.h"

#include "bind/bind.h"
#include "gui/face.h"
#include "gui/preload.h"
#include "gui/gui.h"
#include "loader/loader.h"
#include "loader/view.h"
#include "text/text.h"

#include "datacenter/topics/face.h"
#include "osal/log.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

LOG_MODULE_DECLARE(gui, CONFIG_JANUS_GUI_LOG_LEVEL);

#define NAME_LEN WF_NAME_LEN
#define PATH_LEN WF_PATH_LEN
/*
 * Faces registered at a time, each as a component of its own: the face in use, and in the
 * picker the card in the middle and those beside it, which are built live (wm/face)
 */
#define WF_FACES 4

/* A face registered as component s_comp_name[k], s_faces[k], and what is built of it */
struct wf_face {
	struct face_meta m;
	bool reg;
	/* How many faces of it are built */
	unsigned int live;
	/*
	 * Its options and slots, face.opt<i> and face.slot<i> in its component's own scope, from
	 * its record: each face built shows its own. Allocated as it is registered, and LVGL's from
	 * then on: it frees a scope's subjects as it drops the component. NULL while it is not
	 * registered.
	 */
	lv_subject_t *opt[WF_MAX_OPTIONS], *slot[WF_MAX_SLOTS];
};

static const char *const s_comp_name[WF_FACES] = { "face0", "face1", "face2", "face3" };
static struct wf_face s_faces[WF_FACES];
/*
 * Indexes into s_faces, -1 for none: the face in use; the one registered ahead,
 * gui_face_prepare(), so that putting it on or drawing it registers nothing; and the one whose
 * elements are being created, which Complication, Ring and Bar take as theirs
 */
static int s_cur = -1;
static int s_ready = -1;
static int s_building = -1;
/* What a slot shows where there is no face: nothing */
static lv_subject_t *s_no_slot;
static bool s_sync_due;
static void (*s_on_change)(void *user);
static void *s_on_change_user;

/*
 * The faces tried, by building them, and whether they build: gui_faces() leaves out those that do
 * not. /sys does not change while the system runs, so what is found holds till it starts again,
 * and is kept in memory only.
 */
struct tried {
	char name[NAME_LEN];
	bool builds;
};

static struct tried *s_tried;
static size_t s_ntried;

static struct wf_face *face_of(int face)
{
	return &s_faces[face >= 0 && face < WF_FACES ? face : 0];
}

lv_subject_t *watchface_slot_subject(int face, size_t i)
{
	lv_subject_t *s = face_of(face)->slot[i < WF_MAX_SLOTS ? i : 0];

	return s ? s : s_no_slot;
}

const struct wf_look *watchface_look(int face, int k)
{
	return &face_of(face)->m.look[k >= 0 && k < WF_MAX_THINGS ? k : 0];
}

int watchface_building(void)
{
	return s_building >= 0 ? s_building : s_cur;
}

const char *watchface_component(void)
{
	return s_cur < 0 ? NULL : s_comp_name[s_cur];
}

const char *gui_face_current(void)
{
	return s_cur < 0 ? "" : s_faces[s_cur].m.name;
}

/* ---------------------------------------------------------------- faces tried */

static const struct tried *tried(const char *name)
{
	for (size_t i = 0; i < s_ntried; i++) {
		if (strcmp(s_tried[i].name, name) == 0)
			return &s_tried[i];
	}
	return NULL;
}

/* Whether the face called name was tried, and does not build */
static bool left_out(const char *name)
{
	const struct tried *t = tried(name);

	return t && !t->builds;
}

/*
 * Remember whether the face called name builds, if it was not tried before; a face that does not,
 * its face.txt reading (txt), is said to be left out. One whose face.txt does not read, which
 * gui_faces() leaves out anyway, said to be by read_meta(), is remembered as not building, to be
 * tried no more. False if memory ran out, and nothing is remembered.
 */
static bool judge(const char *name, bool builds, bool txt)
{
	struct tried *t;

	if (tried(name))
		return true;
	t = lv_realloc(s_tried, (s_ntried + 1) * sizeof(*t));
	if (t == NULL)
		return false;
	s_tried = t;
	t = &s_tried[s_ntried++];
	lv_snprintf(t->name, sizeof(t->name), "%s", name);
	t->builds = builds;
	if (!builds && txt)
		LOG_INF("face: S:faces/%s/face.xml: does not build, left out", name);
	return true;
}

/* ---------------------------------------------------------------- options and slots */

/* Face k's record into its subjects, each value checked against its face.txt */
static void set_subjects(int k)
{
	struct wf_face *f = &s_faces[k];
	struct face_record r;

	watchface_store_get(f->m.name, &r);
	for (size_t i = 0; i < WF_MAX_OPTIONS; i++) {
		int32_t v = r.opt[i];
		int32_t n = i < f->m.noption ? (int32_t)f->m.nvalue[i] : 1;

		bind_changes(f->opt[i]);
		lv_subject_set_int(f->opt[i], v < n ? v : 0);
	}
	for (size_t i = 0; i < WF_MAX_SLOTS; i++) {
		int32_t v = r.slot[i];
		int t = complication_thing("none");

		/* 0 is the default; v the slot's v-th thing; any other the default as well */
		if (i < f->m.nslot) {
			t = f->m.slot[i].def;
			if (v > 0 && (size_t)v <= f->m.slot[i].nthing)
				t = f->m.slot[i].thing[v - 1];
		}
		bind_changes(f->slot[i]);
		lv_subject_set_int(f->slot[i], t);
	}
}

/* ---------------------------------------------------------------- registering */

/* Face k's component is dropped, and with it, by LVGL, its subjects */
static void drop(int k)
{
	struct wf_face *f = &s_faces[k];

	loader_component_drop(s_comp_name[k]);
	memset(f->opt, 0, sizeof(f->opt));
	memset(f->slot, 0, sizeof(f->slot));
	f->reg = false;
}

/*
 * One of face k's subjects, at value, into its component's scope as name; -1 if memory ran out,
 * the subject freed then
 */
static int add_subject(int k, const char *name, int32_t value, lv_subject_t **out)
{
	lv_subject_t *s = lv_subject_create(LV_SUBJECT_TYPE_INT);

	if (s == NULL)
		return -1;
	lv_subject_set_int(s, value);
	if (loader_subject(s_comp_name[k], name, s) != 0) {
		lv_subject_delete(s);
		return -1;
	}
	*out = s;
	return 0;
}

/* Face k lets go of its component, unless it is in use, registered ahead or built */
static void release(int k)
{
	struct wf_face *f;

	if (k < 0)
		return;
	f = &s_faces[k];
	if (!f->reg || k == s_cur || k == s_ready || f->live > 0)
		return;
	drop(k);
}

static int find(const char *name)
{
	for (int k = 0; k < WF_FACES; k++) {
		if (s_faces[k].reg && strcmp(s_faces[k].m.name, name) == 0)
			return k;
	}
	return -1;
}

/* A component no face holds, the face that had it let go of if need be; -1 if none.
 * When reclaim_check is true, cancels an in-progress background validation if all
 * slots are busy so foreground actions win. */
static int free_component_opt(bool reclaim_check)
{
	for (int k = 0; k < WF_FACES; k++) {
		if (!s_faces[k].reg)
			return k;
	}
	/* Faces whose last one built was deleted since, their components not yet let go */
	for (int k = 0; k < WF_FACES; k++) {
		release(k);
		if (!s_faces[k].reg)
			return k;
	}
	if (reclaim_check && watchface_check_active()) {
		gui_face_check_cancel();
		for (int k = 0; k < WF_FACES; k++) {
			if (!s_faces[k].reg)
				return k;
		}
	}
	return -1;
}

static const void *staged_txt_owner(const char *name);

/*
 * The face called name, registered: as it is if it is already, else using catalog metadata
 * (or staged face.txt bytes held by txt_owner / boot / pending_set) and registered from its
 * face.xml into a free component, with subjects of its own set from its record. Its index, or -1
 * if it does not load or every component is held; *txt false if its face.txt is unavailable or
 * invalid. Never reads face.txt synchronously from storage. Not from a face's DELETE event: the
 * component let go of here may be that face's, whose styles it still has.
 */
static int register_face_opt(const char *name, bool *txt, const void *txt_owner, bool reclaim_check)
{
	char path[PATH_LEN], sub[24];
	const struct face_meta *cached;
	struct wf_face *f;
	int k = find(name);

	if (txt)
		*txt = true;
	if (k >= 0)
		return k;
	k = free_component_opt(reclaim_check);
	if (k < 0) {
		LOG_INF("face: no component is free for %s", name);
		return -1;
	}
	f = &s_faces[k];
	cached = catalog_meta(name);
	if (cached) {
		f->m = *cached;
	} else {
		if (!txt_owner)
			txt_owner = staged_txt_owner(name);
		if (!txt_owner || !face_meta_parse_staged(&f->m, name, txt_owner)) {
			if (txt)
				*txt = false;
			return -1;
		}
	}
	lv_snprintf(path, sizeof(path), "%sface.xml", f->m.dir);
	if (loader_component(s_comp_name[k], path) != 0)
		return -1;
	for (size_t i = 0; i < WF_MAX_OPTIONS; i++) {
		lv_snprintf(sub, sizeof(sub), "face.opt%u", (unsigned int)i);
		if (add_subject(k, sub, 0, &f->opt[i]) != 0)
			goto fail;
	}
	for (size_t i = 0; i < WF_MAX_SLOTS; i++) {
		lv_snprintf(sub, sizeof(sub), "face.slot%u", (unsigned int)i);
		if (add_subject(k, sub, complication_thing("none"), &f->slot[i]) != 0)
			goto fail;
	}
	f->reg = true;
	set_subjects(k);
	return k;
fail:
	drop(k);
	return -1;
}

static int register_face(const char *name, bool *txt)
{
	return register_face_opt(name, txt, NULL, true);
}

static int register_name(const char *name)
{
	return register_face_opt(name, NULL, NULL, true);
}

/* face/watchface: the face in use, and its record */
static void publish(void)
{
	struct dc_face_watchface w = { 0 };
	struct face_record r;

	if (s_cur < 0)
		return;
	watchface_store_get(s_faces[s_cur].m.name, &r);
	lv_snprintf(w.name, sizeof(w.name), "%s", s_faces[s_cur].m.name);
	w.opt0 = r.opt[0];
	w.opt1 = r.opt[1];
	w.opt2 = r.opt[2];
	w.opt3 = r.opt[3];
	w.slot0 = r.slot[0];
	w.slot1 = r.slot[1];
	w.slot2 = r.slot[2];
	w.slot3 = r.slot[3];
	dc_publish(&dc_face_watchface, &w, sizeof(w));
}

/*
 * Face k, registered, is the one in use from now, published; the one registered ahead, if it is
 * another, is let go of
 */
static void use_face(int k)
{
	int ready = s_ready;

	s_cur = k;
	s_ready = -1;
	if (ready != k)
		release(ready);
	text_set_face_dir(s_faces[k].m.dir);
	set_subjects(k);
	/* What the slots show now may be data nothing else on screen was bound to */
	bind_sync();
	LOG_INF("face: %s", s_faces[k].m.name);
	publish();
}

/* The face stored as the one in use, or the default */
static const char *wanted(void)
{
	const char *want = watchface_store_use();

	return want[0] ? want : CONFIG_JANUS_FACE_DEFAULT;
}

static enum gui_load request_face(const void *owner, const char *name)
{
	char path[PATH_LEN];

	if (!face_name_ok(name))
		return GUI_LOAD_FAILED;
	lv_snprintf(path, sizeof(path), "S:faces/%s/face.xml", name);
	return gui_preload(owner, path);
}

static enum gui_load request_face_txt(const void *owner, const char *name)
{
	char path[PATH_LEN];

	if (!face_name_ok(name))
		return GUI_LOAD_FAILED;
	lv_snprintf(path, sizeof(path), "S:faces/%s/face.txt", name);
	return gui_preload(owner, path);
}

/* Keep the fallback independent. Failure of either request still permits
 * the other face to build. Navigation decides whether to show recovery. */
static int boot_selected;
static int boot_selected_txt;
static int boot_default;
static int boot_default_txt;

bool gui_face_boot_ready(void)
{
	const char *name = wanted();
	enum gui_load selected = request_face(&boot_selected, name);
	enum gui_load selected_txt = request_face_txt(&boot_selected_txt, name);
	enum gui_load fallback = GUI_READY;
	enum gui_load fallback_txt = GUI_READY;

	if (strcmp(name, CONFIG_JANUS_FACE_DEFAULT)) {
		fallback = request_face(&boot_default, CONFIG_JANUS_FACE_DEFAULT);
		fallback_txt = request_face_txt(&boot_default_txt, CONFIG_JANUS_FACE_DEFAULT);
	}
	return selected != GUI_LOADING && selected_txt != GUI_LOADING && fallback != GUI_LOADING &&
	       fallback_txt != GUI_LOADING;
}

void gui_face_boot_release(void)
{
	gui_preload_release(&boot_selected);
	gui_preload_release(&boot_selected_txt);
	gui_preload_release(&boot_default);
	gui_preload_release(&boot_default_txt);
}

/* The face stored as the one in use, or the default if that one does not load */
static bool register_wanted(void)
{
	const char *want = wanted();
	bool txt;
	int k = register_face(want, &txt);

	/* The first face, with every component free: it does not load */
	if (k < 0 && s_cur < 0)
		judge(want, false, txt);
	if (k < 0) {
		/* The default face is in use already, or it is the one that failed */
		if (strcmp(want, CONFIG_JANUS_FACE_DEFAULT) == 0 ||
		    (s_cur >= 0 && strcmp(s_faces[s_cur].m.name, CONFIG_JANUS_FACE_DEFAULT) == 0))
			return false;
		LOG_INF("face: using %s", CONFIG_JANUS_FACE_DEFAULT);
		k = register_name(CONFIG_JANUS_FACE_DEFAULT);
		if (k < 0)
			return false;
	}
	use_face(k);
	return true;
}

static void drop_unused(void *user)
{
	release((int)(intptr_t)user);
}

static void sync_later(void *unused)
{
	LV_UNUSED(unused);
	s_sync_due = false;
	bind_sync();
}

static bool any_built(void)
{
	for (int k = 0; k < WF_FACES; k++) {
		if (s_faces[k].live > 0)
			return true;
	}
	return false;
}

static void face_deleted(lv_event_t *e)
{
	int k = (int)(intptr_t)lv_event_get_user_data(e);

	s_faces[k].live--;
	watchface_clock_run(any_built());
	/*
	 * What only it was bound to is let go, after: a face deleted with its parent, as a live
	 * picture is, is not deleted through gui_face_delete()
	 */
	if (!s_sync_due) {
		s_sync_due = true;
		lv_async_call(sync_later, NULL);
	}
	/* Not while the face is being deleted: it still has the component's styles */
	if (s_faces[k].live == 0)
		lv_async_call(drop_unused, (void *)(intptr_t)k);
}

/* Face k, registered, built under parent; NULL if it does not build */
static lv_obj_t *build(lv_obj_t *parent, int k)
{
	lv_obj_t *face;

	s_building = k;
	face = loader_create(parent, s_comp_name[k]);
	s_building = -1;
	if (face == NULL)
		return NULL;
	s_faces[k].live++;
	watchface_clock_run(true);
	lv_obj_add_event_cb(face, face_deleted, LV_EVENT_DELETE, (void *)(intptr_t)k);
	bind_sync();
	return face;
}

lv_obj_t *gui_face_create(lv_obj_t *parent)
{
	lv_obj_t *face;
	int old, k;

	if (s_cur < 0 && !register_wanted())
		return NULL;
	face = build(parent, s_cur);
	/* Built, it need not be tried again */
	judge(s_faces[s_cur].m.name, face != NULL, true);
	if (face == NULL && strcmp(s_faces[s_cur].m.name, CONFIG_JANUS_FACE_DEFAULT) != 0) {
		LOG_INF("face: %s does not build, using %s", s_faces[s_cur].m.name,
			CONFIG_JANUS_FACE_DEFAULT);
		k = register_name(CONFIG_JANUS_FACE_DEFAULT);
		if (k >= 0) {
			old = s_cur;
			use_face(k);
			release(old);
			face = build(parent, s_cur);
		}
	}
	return face;
}

lv_obj_t *watchface_build(lv_obj_t *parent, const char *name)
{
	int k;

	if (name == NULL || (s_cur >= 0 && strcmp(name, s_faces[s_cur].m.name) == 0))
		return gui_face_create(parent);
	k = register_name(name);
	return k < 0 ? NULL : build(parent, k);
}

void watchface_abort(struct face_build *job)
{
	gui_preload_release(job);
	if (!job->view)
		return;
	view_end(job->view, false);
	job->view = NULL;
	bind_sync();
	s_faces[job->index].live--;
	watchface_clock_run(any_built());
	release(job->index);
}

/* Keep the component and subjects alive across turns. The completed face
 * inherits the reference, just as a synchronous build does. */
int watchface_step(struct face_build *job, lv_obj_t *parent, const char *name)
{
	uint32_t stamp;
	lv_obj_t *obj;
	int k, rc;

	if (!job->view) {
		const void *txt_owner = NULL;

		/* Foreground builds win over background validation. */
		if (watchface_check_active())
			gui_face_check_cancel();
		if (name && find(name) < 0 && !catalog_meta(name)) {
			enum gui_load state = request_face_txt(job, name);

			if (state == GUI_LOADING)
				return 0;
			if (state != GUI_READY) {
				gui_preload_release(job);
				return -1;
			}
			txt_owner = job;
		}
		k = name ? register_face_opt(name, NULL, txt_owner, true) : s_cur;
		if (txt_owner)
			gui_preload_release(job);
		if (k < 0)
			return -1;
		job->view = view_begin(parent, s_comp_name[k]);
		if (!job->view) {
			release(k);
			return -1;
		}
		job->index = k;
		s_faces[k].live++;
		return 0;
	}
	k = job->index;
	loader_capture_begin();
	stamp = ui_trace_begin();
	s_building = k;
	rc = view_step(job->view);
	s_building = -1;
	ui_trace_end(UI_CREATE, stamp, rc == 1);
	if (loader_capture_end() || rc < 0) {
		watchface_abort(job);
		return -1;
	}
	if (!rc)
		return 0;
	obj = view_end(job->view, true);
	job->view = NULL;
	if (!lv_obj_add_event_cb(obj, face_deleted, LV_EVENT_DELETE, (void *)(intptr_t)k)) {
		lv_obj_delete(obj);
		bind_sync();
		s_faces[k].live--;
		watchface_clock_run(any_built());
		release(k);
		return -1;
	}
	watchface_clock_run(true);
	bind_sync();
	return 1;
}

struct gui_face_sample {
	struct face_build job;
	lv_obj_t *screen;
	bool ready;
};

int gui_face_sample_step(struct gui_face_sample **request, lv_obj_t **host)
{
	struct gui_face_sample *s;
	int rc;

	if (!request || !host)
		return -1;
	*host = NULL;
	s = *request;
	if (!s) {
		s = lv_malloc_zeroed(sizeof(*s));
		if (!s)
			return -1;
		s->screen = lv_obj_create(NULL);
		if (!s->screen) {
			lv_free(s);
			return -1;
		}
		lv_obj_remove_style_all(s->screen);
		lv_obj_set_style_bg_opa(s->screen, LV_OPA_COVER, 0);
		lv_obj_set_style_bg_color(s->screen, lv_color_black(), 0);
		*request = s;
	}
	if (!s->ready) {
		rc = watchface_step(&s->job, s->screen, NULL);
		if (rc != 1)
			return rc;
		gui_layout(s->screen);
		s->ready = true;
	}
	*host = s->screen;
	return 1;
}

void gui_face_sample_release(struct gui_face_sample **request)
{
	struct gui_face_sample *s = request ? *request : NULL;

	if (!s)
		return;
	*request = NULL;
	watchface_abort(&s->job);
	gui_face_delete(s->screen);
	lv_free(s);
}

void gui_face_delete(lv_obj_t *face)
{
	if (face == NULL)
		return;
	lv_obj_delete(face);
	/* What only the face was bound to is let go */
	bind_sync();
}

void gui_face_on_change(void (*cb)(void *user), void *user)
{
	s_on_change = cb;
	s_on_change_user = user;
}

/*
 * Face k, registered, put on in place of the one in use, which stays registered while faces of
 * it are built: kept as the face in use, and the window management builds it
 */
static void switch_to(int k)
{
	int old = s_cur;

	use_face(k);
	watchface_store_put_use(s_faces[k].m.name);
	if (s_on_change)
		s_on_change(s_on_change_user);
	release(old);
}

int gui_face_put_on(const char *name)
{
	int k;

	if (name == NULL || s_cur < 0)
		return -1;
	if (strcmp(name, s_faces[s_cur].m.name) == 0)
		return 0;
	k = register_name(name);
	if (k < 0)
		return -1;
	switch_to(k);
	return 0;
}

int gui_face_prepare(const char *name)
{
	int old = s_ready, k;

	if (name == NULL) {
		s_ready = -1;
		release(old);
		return 0;
	}
	if (s_cur < 0)
		return -1;
	if (strcmp(name, s_faces[s_cur].m.name) == 0)
		return 0;
	k = register_name(name);
	if (k < 0)
		return -1;
	s_ready = k;
	if (old != k)
		release(old);
	return 0;
}

static const void *staged_txt_owner(const char *name)
{
	const void *owner = watchface_apply_txt_owner(name);

	if (owner)
		return owner;
	if (strcmp(wanted(), name) == 0 && gui_preload_data(&boot_selected_txt, NULL))
		return &boot_selected_txt;
	if (strcmp(CONFIG_JANUS_FACE_DEFAULT, name) == 0 &&
	    gui_preload_data(&boot_default_txt, NULL))
		return &boot_default_txt;
	return NULL;
}

int watchface_cur(void)
{
	return s_cur;
}

int watchface_find(const char *name)
{
	return find(name);
}

bool watchface_left_out(const char *name)
{
	return left_out(name);
}

int watchface_register(const char *name)
{
	return register_name(name);
}

void watchface_set_subjects(int k)
{
	set_subjects(k);
}

void watchface_switch_to(int k)
{
	switch_to(k);
}

void watchface_publish(void)
{
	publish();
}

enum gui_load watchface_preload_xml(const void *owner, const char *name)
{
	return request_face(owner, name);
}

enum gui_load watchface_preload_txt(const void *owner, const char *name)
{
	return request_face_txt(owner, name);
}

int gui_face_init(void)
{
	if (!s_no_slot)
		s_no_slot = lv_subject_create(LV_SUBJECT_TYPE_INT);
	if (!s_no_slot)
		return -1;
	lv_subject_set_int(s_no_slot, complication_thing("none"));
	if (complication_init() != 0)
		return -1;
	if (watchface_apply_init() != 0)
		return -1;
	/* Followed from now on: subscribed to at once, and caught up before the first face */
	bind_sync();
	return 0;
}

/* ---------------------------------------------------------------- the faces there are */

unsigned int watchface_list_reads(void)
{
	return catalog_reads();
}

int gui_faces_load(void)
{
	if (catalog_load() < 0)
		return -1;
	return (int)gui_faces(NULL, 0);
}

void gui_faces_load_cancel(void)
{
	catalog_cancel();
}

size_t gui_faces(struct gui_face_info *out, size_t max)
{
	size_t count = catalog_count();
	size_t n = 0;

	if ((out != NULL && max == 0) || !catalog_ready())
		return 0;
	for (size_t i = 0; i < count; i++) {
		const struct gui_face_info *info = catalog_at(i);

		if (left_out(info->name))
			continue;
		if (out != NULL) {
			if (n == max)
				break;
			out[n] = *info;
		}
		n++;
	}
	return n;
}

/* ---------------------------------------------------------------- incremental validation */

bool watchface_tried(const char *name)
{
	return tried(name) != NULL;
}

bool watchface_judge(const char *name, bool builds, bool txt)
{
	return judge(name, builds, txt);
}

bool watchface_skip_for_boot(const char *name)
{
	return s_cur < 0 && strcmp(name, wanted()) == 0;
}

bool watchface_has_component(const char *name)
{
	return find(name) >= 0 || free_component_opt(false) >= 0;
}

int watchface_check_begin(struct face_build *job, lv_obj_t *parent, const char *name, bool *txt)
{
	int k;

	*txt = true;
	if (find(name) < 0 && free_component_opt(false) < 0)
		return -2;
	k = register_face_opt(name, txt, NULL, false);
	if (k < 0)
		return -1;
	job->view = view_begin(parent, s_comp_name[k]);
	if (!job->view) {
		release(k);
		return -2;
	}
	job->index = k;
	s_faces[k].live++;
	return 0;
}

int watchface_check_step(struct face_build *job)
{
	uint32_t stamp;
	int warnings;
	int rc;

	loader_capture_begin();
	stamp = ui_trace_begin();
	s_building = job->index;
	rc = view_step(job->view);
	s_building = -1;
	ui_trace_end(UI_CREATE, stamp, rc == 1);
	warnings = loader_capture_end();
	if (warnings > 0 || rc < 0)
		return -1;
	return rc;
}

void watchface_check_finish(struct face_build *job)
{
	if (!job->view)
		return;
	view_end(job->view, false);
	job->view = NULL;
	s_faces[job->index].live--;
	release(job->index);
	bind_sync();
}

/* ---------------------------------------------------------------- pictures */

bool watchface_known(const char *name)
{
	return catalog_contains(name);
}

int watchface_ready(void)
{
	return s_ready;
}

void watchface_release(int k)
{
	release(k);
}

const char *watchface_comp_name(int k)
{
	return s_comp_name[k];
}

const char *watchface_dir(int k)
{
	return k < 0 ? NULL : s_faces[k].m.dir;
}

void watchface_hold(int k)
{
	s_faces[k].live++;
}

void watchface_unhold(int k)
{
	s_faces[k].live--;
}

void watchface_set_building(int k)
{
	s_building = k;
}
