/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Register staged plans and construct GUI objects on the GUI thread.
 */
#ifndef GUI_LOADER_LOADER_H
#define GUI_LOADER_LOADER_H

#include "datacenter/datacenter.h"
#include "lvgl.h"

/* Count renderer warnings during a build. Captures cannot nest. */
void loader_init(void);
void loader_capture_begin(void);
int loader_capture_end(void);
/* Drop the renderer's log lines while set, around a lookup in a font face that another face
 * of the same view may answer. GUI thread. */
void loader_log_quiet(bool quiet);

/* Register a ready S: resource. The plan owns a lease until the last
 * component reference goes away. Dropping it also clears app events. */
int loader_component(const char *name, const char *path);
void loader_component_drop(const char *name);
lv_obj_t *loader_create(lv_obj_t *parent, const char *name);

/* A component takes ownership of its subjects on successful registration.
 * A NULL component names permanent system subjects. */
int loader_subject(const char *component, const char *name, lv_subject_t *subject);
lv_subject_t *loader_subject_find(const char *component, const char *name);

int loader_app_events(const char *component, const struct dc_topic *events);
void loader_app_events_drop(const char *component);
int loader_action(const char *name, lv_event_cb_t callback);
/* What a Switch, a Slider or a Picker shows, as its onChange tells it: a state, a value, the index
 * of an option or the number a range Picker's option stands for. False for any other object */
bool loader_value(lv_obj_t *obj, int32_t *value);

/* Register before parsing. The name and NULL-terminated attribute list
 * have static lifetime. Invoke attr in declaration order. */
int loader_add_widget(const char *name, lv_obj_t *(*create)(lv_obj_t *parent),
		      const char *const *attrs,
		      void (*attr)(lv_obj_t *obj, const char *name, const char *value));
bool loader_is_widget(lv_obj_t *obj, const char *name);
/* The subject that an attribute of a registered widget names as bind does: one of the page's own
 * component, or a system one. From within attr only. NULL if there is none, with a warning that
 * fails the page. */
lv_subject_t *loader_attr_subject(const char *name);

/*
 * Each font face (loader/fonts.h) remembers what a character followed by another is, kerning
 * and all, in LOADER_GLYPH_SETS sets of LOADER_GLYPH_WAYS pairs (fonts.c): the set a pair goes
 * into, and how many times the faces of a view had to ask TinyTTF, which reads the font file,
 * as no set held the pair; 0 for a font that is not a view. For tests and measuring.
 * loader_text_ready() probes every face of a view and queues outlines that are not staged.
 */
#define LOADER_GLYPH_SETS 64
#define LOADER_GLYPH_WAYS 4
unsigned int loader_glyph_set(uint32_t letter, uint32_t next);
bool loader_text_ready(const lv_font_t *font, const char *text);
void loader_refresh_fonts(void);
uint32_t loader_glyph_misses(const lv_font_t *font);

#endif /* GUI_LOADER_LOADER_H */
