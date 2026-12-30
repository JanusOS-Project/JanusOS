// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Apps' pages, any number at a time. A page's XML file is registered as a component named after
 * the file, and the app's topics get their subjects in it, so that only that page sees them,
 * each page its own: two pages of one app, both bound to "main.count", are updated each by its
 * subjects, and one goes without the other. Its actions publish on the app's event topic. A file
 * is built once at a time in a language; one built before the language changed may stay beside
 * its successor, whose component has a name of its own.
 */
#include "bind/bind.h"
#include "gui/gui.h"
#include "loader/view.h"
#include "resources/path.h"
#include "text/text.h"
#include "trace/ui.h"
#include "loader/loader.h"
#include "runtime/abi.h"
#include "osal/log.h"

#include <string.h>

LOG_MODULE_DECLARE(gui, CONFIG_JANUS_GUI_LOG_LEVEL);

/* A page built or being built, by what it is built from */
struct live {
	struct live *next;
	const struct gui_app_page *p;
	lv_obj_t *obj;
	lv_obj_t *parent;
	unsigned revision;
	/* The language it was begun in, which its fonts are of */
	char language[8];
	struct view_builder *builder;
	/* Its component: the file's path, with "#<n>" after it while another page has that name */
	char component[];
};

/* Room for the "#<n>" and the NUL */
#define SUFFIX_LEN 12

static struct live *s_live;

static bool current(const struct live *l)
{
	return strcmp(l->language, text_language()) == 0;
}

static struct live *live_of(const struct gui_app_page *p)
{
	for (struct live *l = s_live; l != NULL; l = l->next) {
		if (l->p == p)
			return l;
	}
	return NULL;
}

/* Whether the file is built, or being built, in the language in use */
static bool built(const char *path)
{
	for (struct live *l = s_live; l != NULL; l = l->next) {
		if (current(l) && strcmp(l->p->path, path) == 0)
			return true;
	}
	return false;
}

static bool named(const char *component)
{
	for (struct live *l = s_live; l != NULL; l = l->next) {
		if (strcmp(l->component, component) == 0)
			return true;
	}
	return false;
}

/* Nothing built from the component may be left when it goes, nor any subject of it bound */
static void drop(struct live *l)
{
	bind_drop(l->component);
	loader_component_drop(l->component);
	lv_free(l);
}

void gui_page_cancel(const struct gui_app_page *p)
{
	struct live **link = &s_live;
	while (*link) {
		struct live *l = *link;
		if (l->p == p && !l->obj) {
			*link = l->next;
			view_end(l->builder, false);
			bind_sync();
			drop(l);
			return;
		}
		link = &l->next;
	}
}

static struct live *start(lv_obj_t *parent, const struct gui_app_page *p)
{
	size_t size = strlen(p->path) + SUFFIX_LEN;
	struct live *l;
	if ((p->events && p->events->size != sizeof(struct rtm_event)) || built(p->path))
		return NULL;
	l = lv_malloc_zeroed(sizeof(*l) + size);
	if (!l)
		return NULL;
	l->revision = resource_revision();
	lv_snprintf(l->language, sizeof(l->language), "%s", text_language());
	lv_snprintf(l->component, size, "%s", p->path);
	for (unsigned n = 2; named(l->component); n++)
		lv_snprintf(l->component, size, "%s#%u", p->path, n);
	if (loader_component(l->component, p->path)) {
		lv_free(l);
		return NULL;
	}
	l->p = p;
	l->parent = parent;
	l->next = s_live;
	s_live = l;
	return l;
}

int gui_page_step(lv_obj_t *parent, const struct gui_app_page *p, lv_obj_t **out)
{
	struct live *l;
	uint32_t stamp;
	int rc;
	if (!parent || !p || !p->path || !p->app || !out)
		return -1;
	*out = NULL;
	l = live_of(p);
	if (!l)
		return start(parent, p) ? 0 : -1;
	if (l->obj || parent != l->parent)
		return -1;
	if (l->revision != resource_revision())
		goto fail;
	if (!l->builder) {
		if (loader_app_events(l->component, p->events) ||
		    bind_app(l->component, p->app, p->topics, p->ntopics))
			goto fail;
		l->builder = view_begin(parent, l->component);
		if (!l->builder)
			goto fail;
	}
	loader_capture_begin();
	stamp = ui_trace_begin();
	rc = view_step(l->builder);
	ui_trace_end(UI_CREATE, stamp, rc == 1);
	if (loader_capture_end() || rc < 0)
		goto fail;
	if (!rc)
		return 0;
	l->obj = view_end(l->builder, true);
	l->builder = NULL;
	bind_sync();
	*out = l->obj;
	return 1;
fail:
	gui_page_cancel(p);
	return -1;
}

lv_obj_t *gui_page_create(lv_obj_t *parent, const struct gui_app_page *p)
{
	lv_obj_t *page = NULL;
	while (!gui_page_step(parent, p, &page)) {
	}
	return page;
}

void gui_page_delete(lv_obj_t *page, const struct gui_app_page *p)
{
	struct live **pp = &s_live;
	struct live *l;

	if (page == NULL || p == NULL)
		return;
	while (*pp != NULL && ((*pp)->obj != page || (*pp)->p != p))
		pp = &(*pp)->next;
	l = *pp;
	if (l == NULL)
		return;
	*pp = l->next;
	lv_obj_delete(page);
	/* Its subjects have no widgets bound any more: their topics are let go first */
	bind_sync();
	drop(l);
}

bool gui_page_current(const struct gui_app_page *p)
{
	const struct live *l = p != NULL ? live_of(p) : NULL;

	return l == NULL || current(l);
}
