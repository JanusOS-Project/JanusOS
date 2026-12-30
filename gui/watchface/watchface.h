/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Between the files of the watch face engine: what each face says about its slots and the
 * things in them (watchface.c), and the things themselves (complication.c). Private to the gui;
 * on the gui thread.
 */
#ifndef GUI_WATCHFACE_WATCHFACE_H
#define GUI_WATCHFACE_WATCHFACE_H

#include "gui/preload.h"
#include "lvgl.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Most data slots a face has, and most options; face/watchface has as many */
#define WF_MAX_SLOTS   4
#define WF_MAX_OPTIONS 4
/* The longest name of a face's package, and its NUL: face/watchface's name */
#define WF_NAME_LEN 24
/* Most things there are, and so most a slot's "things =" lists */
#define WF_MAX_THINGS 8
/* Most colour bands, color.below.N, a thing has on a face */
#define WF_MAX_BANDS 4

/*
 * How a face shows a thing: its [thing.<id>] of face.txt. A thing the face says nothing
 * of is white.
 */
struct wf_look {
	lv_color_t color;
	/* color.below.N: the colour below N, by N from low to high */
	size_t nband;
	struct {
		int32_t below;
		lv_color_t color;
	} band[WF_MAX_BANDS];
	/* color.charging, for the battery alone */
	bool has_charging;
	lv_color_t charging;
};

/* ---------------------------------------------------------------- complication.c */

/* Register Complication, Ring and Bar with the loader; 0, or -1 if memory ran out */
int complication_init(void);
/* The thing called id, as an index into the things; -1 if there is none */
int complication_thing(const char *id);
/* How many things there are, "none" the last of them */
size_t complication_things(void);
/* Whether thing k has a ring, which colour bands compare against */
bool complication_has_ring(int k);
/* Whether thing k is the battery, the one thing that may have a colour for charging */
bool complication_is_battery(int k);
/* For the tests: how far a Ring or Bar is filled now, of 360, and in which colour */
int32_t complication_ring_fill(lv_obj_t *ring, lv_color_t *color);

/* ---------------------------------------------------------------- watchface.c */

/*
 * The face whose elements are being created, which they keep as theirs: an index for the two
 * below. The face in use's while no face is being built.
 */
int watchface_building(void);
/* The subject saying what slot i of face shows, as an index into the things */
lv_subject_t *watchface_slot_subject(int face, size_t i);
/* How face shows thing k */
const struct wf_look *watchface_look(int face, int k);
/* For the tests: the component of the face in use, where its subjects are; NULL if none */
const char *watchface_component(void);
/*
 * The face called name built under parent, live: gui_face_create() if it is the face in use or
 * name is NULL, otherwise registered if need be and built with its own options and slots. NULL
 * if it does not load or build, or no component is free for it.
 */
lv_obj_t *watchface_build(lv_obj_t *parent, const char *name);

struct face_build {
	struct view_builder *view;
	int index;
};
int watchface_step(struct face_build *job, lv_obj_t *parent, const char *name);
void watchface_abort(struct face_build *job);
/*
 * For the tests: how many times the directory listing of S:faces was completed
 * by the asynchronous catalog loader.
 */
unsigned int watchface_list_reads(void);
/*
 * Whether name is present in the loaded face catalog. Non-blocking: returns false
 * when the catalog has not been loaded yet.
 */
bool watchface_known(const char *name);
/* Helpers for apply.c and render.c: state, component lookup/registration and commit. */
int watchface_cur(void);
int watchface_ready(void);
int watchface_find(const char *name);
bool watchface_left_out(const char *name);
int watchface_register(const char *name);
void watchface_release(int k);
const char *watchface_comp_name(int k);
const char *watchface_dir(int k);
void watchface_hold(int k);
void watchface_unhold(int k);
void watchface_set_building(int k);
void watchface_set_subjects(int k);
void watchface_switch_to(int k);
void watchface_publish(void);
enum gui_load watchface_preload_xml(const void *owner, const char *name);
enum gui_load watchface_preload_txt(const void *owner, const char *name);

/* ---------------------------------------------------------------- render.c */

struct face_render {
	struct view_builder *view;
	lv_obj_t *scr;
	int index;
	bool other;
	bool prepared;
};

/* Begin an incremental off-screen render of name; 0 or -1. */
int watchface_render_begin(struct face_render *r, const char *name);
/* Advance one build step; 0 to continue, 1 with *out set on completion, -1 on failure. */
int watchface_render_step(struct face_render *r, lv_draw_buf_t **out);
/* Abort an active render and release its screen, builder and component. */
void watchface_render_cancel(struct face_render *r);

/* ---------------------------------------------------------------- apply.c */

/* Register the face/watchface_set command handler on the GUI executor; 0 or -1. */
int watchface_apply_init(void);
/* Staged face.txt preload owner held by an active face/watchface_set for name, or NULL. */
const void *watchface_apply_txt_owner(const char *name);

/* ---------------------------------------------------------------- store.c */

/* The record's version, which a record of another is not read as */
#define FACE_RECORD_VERSION 1

/*
 * How a face is set up, kept for each face changed from its defaults: the value chosen for each
 * option, 0 the first, and what each slot shows, 0 its default, k the k-th thing face.txt lists
 * for it. Values the face does not have are taken as 0. Stored as it is, face/<name>.
 */
struct face_record {
	uint8_t version;
	uint8_t opt[WF_MAX_OPTIONS];
	uint8_t slot[WF_MAX_SLOTS];
};

/* The face in use when it was last stored; "" if none is */
const char *watchface_store_use(void);
/* The record of the face called name into rec; false if it has none, rec at the defaults */
bool watchface_store_get(const char *name, struct face_record *rec);
/* Keep rec as the record of the face called name; stored if it changed */
void watchface_store_put(const char *name, const struct face_record *rec);
/* Keep name as the face in use; stored if it changed */
void watchface_store_put_use(const char *name);

/* ---------------------------------------------------------------- clock.c */

/*
 * Publish face/clock every second, or stop: while a face is built. Starting publishes the
 * second at once, before the face binds it.
 */
void watchface_clock_run(bool run);

#endif /* GUI_WATCHFACE_WATCHFACE_H */
