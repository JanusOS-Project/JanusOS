/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The data bridge: an LVGL subject for every field of a state topic, named "<topic>.<field>",
 * which pages bind their widgets to. A topic is subscribed to, on the gui's executor, only while
 * a widget is bound to one of its subjects; each value it delivers goes into the subjects, and
 * LVGL redraws what is bound to those that changed. Private to the gui; on the gui thread.
 *
 * A number and a flag have an integer subject, a string a string subject, and a series, a field of
 * type DC_U16S, a pointer subject whose pointer stays the same: bind_series() reads it.
 *
 * The system's topics are registered where every page sees them; an app's only in its page.
 */
#ifndef GUI_BIND_BIND_H
#define GUI_BIND_BIND_H

#include "datacenter/datacenter.h"
#include "lvgl.h"

#include <stddef.h>

/*
 * Give the system's state topics, those of dc_topics[], their subjects, where every page sees
 * them; after dc_init() and loader_init(). 0, or -1 if memory ran out.
 */
int bind_init(void);

/*
 * Give an app's state topics their subjects, registered in a component, the app's page, under
 * their short names: "main.count" for the field count of "<app>/main". 0, or -1 if a topic is
 * not named after app or memory ran out, and then none of them have any.
 */
int bind_app(const char *component, const char *app, const struct dc_topic *const *topics,
	     size_t ntopics);

/*
 * Forget the subjects registered in a component, before it is dropped: nothing built from it
 * may be left. LVGL frees them with it.
 */
void bind_drop(const char *component);

/* A series as its subject has it */
struct bind_series {
	uint16_t count;
	uint16_t values[];
};

/*
 * The series of a subject, which stays where it is as long as the subject; its observers are told
 * once other values are in it. NULL for a subject of any other field.
 */
const struct bind_series *bind_series(lv_subject_t *subject);

/*
 * Once a page has been built or deleted: subscribe to the topics now bound to, catching their
 * subjects up at once, and end the subscriptions of those no longer bound to.
 */
void bind_sync(void);

/*
 * A subject is about to take another value: tell so of each widget bound to it, for the pictures of
 * the pages that LVGL does not draw (gui/still.h). For whoever sets a subject a page is bound to.
 */
void bind_changes(lv_subject_t *subject);

#endif /* GUI_BIND_BIND_H */
