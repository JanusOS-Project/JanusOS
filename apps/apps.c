// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The catalog of launcher destinations: the apps built into the firmware (builtin.c) until main/
 * registers the firmware's, which adds window management's system surfaces.
 */
#include "apps/apps.h"
#include "datacenter/fields.h"
#include "datacenter/topics/phone.h"
#include "datacenter/topics/topics.h"
#include "osal/osal.h"
#include "runtime/app.h"

#include <stdlib.h>

#include <string.h>

static struct apps_catalog s_catalog = { .items = apps_builtin };
static bool s_registered;

const struct apps_catalog *apps_catalog(void)
{
	/* A constant of another file, which no initializer may have */
	if (!s_registered)
		s_catalog.count = apps_builtin_count;
	return &s_catalog;
}

#define APPS_ROOT   "S:apps/"
#define SYSTEM_ROOT "S:system/"

/*
 * How much of path is the directory d's pages must be in: an application's S:apps/, a system
 * surface's S:system/<name>/. 0 if path is not in it, so an application never names a path under
 * S:system/ and a surface never one under S:apps/ or another surface's directory.
 */
static size_t page_root(const struct apps_desc *d, const char *path)
{
	const size_t sys = sizeof(SYSTEM_ROOT) - 1;
	size_t n;

	if (!d->system)
		return strncmp(path, APPS_ROOT, sizeof(APPS_ROOT) - 1) ? 0 : sizeof(APPS_ROOT) - 1;
	n = strlen(d->name);
	if (strncmp(path, SYSTEM_ROOT, sys) || strncmp(path + sys, d->name, n) ||
	    path[sys + n] != '/')
		return 0;
	return sys + n + 1;
}

/* Named, in d's directory, a file below it without "." or ".." steps, ending in .xml */
static bool valid_page(const struct apps_desc *d, const struct apps_page *p)
{
	const char *path = p->path;
	size_t root;

	if (!p->name || !*p->name || !path)
		return false;
	root = page_root(d, path);
	return root && path[root] && !strstr(path, "//") && !strstr(path, "/../") &&
	       !strstr(path, "/./") && !strpbrk(path + root, ":\\") && strlen(path) > root + 4 &&
	       !strcmp(path + strlen(path) - 4, ".xml");
}

/* An application has an entry, a system surface a controller with both calls: never both */
static bool valid_kind(const struct apps_desc *d)
{
	if (d->system)
		return !d->entry && d->system->enter && d->system->leave;
	return d->entry != NULL;
}

/* A page in the strip is in sight without being opened: there is no holding it back */
static bool valid_needs(const struct apps_desc *d)
{
	const struct dc_field *f;

	if (!d->needs)
		return true;
	f = dc_field_find(&dc_phone_features, d->needs);
	return f && f->type == DC_U8 && (d->flags & APP_NO_ROOT);
}

/* The strip is made before the data center is, when nobody knows what the watch has */
static bool valid_only_with(const struct apps_desc *d)
{
	return !d->only_with || (d->only_with->kind == DC_STATE && (d->flags & APP_NO_ROOT));
}

static bool valid_app(const struct apps_desc *d, bool (*exists)(const char *))
{
	if (!d || !d->name || !*d->name || strlen(d->name) >= RTM_NAME_MAX ||
	    strchr(d->name, '/') || !valid_kind(d) || !valid_needs(d) || !valid_only_with(d) ||
	    !d->pages || !d->npages ||
	    !rtm_app_topics_valid(d->name, d->topics, d->ntopics, d->events))
		return false;
	for (size_t i = 0; i < d->npages; i++) {
		const struct apps_page *p = d->pages + i;

		if (!valid_page(d, p) || (exists && !exists(p->path)))
			return false;
		for (size_t j = 0; j < i; j++)
			if (!strcmp(p->name, d->pages[j].name))
				return false;
	}
	return (!d->home || apps_page_find(d, d->home)) &&
	       (!d->root_page || apps_page_find(d, d->root_page));
}

static int compare_keys(const void *a, const void *b)
{
	return strcmp(*(const char *const *)a, *(const char *const *)b);
}

bool apps_validate(const struct apps_catalog *catalog, bool (*exists)(const char *))
{
	const char **keys;
	size_t n = 0;
	const size_t max = SIZE_MAX / sizeof(*keys);

	if (!catalog || !catalog->items || catalog->count > max / 2)
		return false;
	if (!catalog->count)
		return true;
	for (size_t i = 0; i < catalog->count; i++) {
		const struct apps_desc *app = catalog->items[i];

		if (!app || n == max || app->npages > max - n - 1 || !valid_app(app, exists))
			return false;
		n += 1 + app->npages;
	}
	/* LVGL registers XML by full path, so paths are unique across apps too. */
	keys = osal_malloc(n * sizeof(*keys));
	if (!keys)
		return false;
	n = 0;
	for (size_t i = 0; i < catalog->count; i++) {
		const struct apps_desc *app = catalog->items[i];

		keys[n++] = app->name;
		for (size_t k = 0; k < app->npages; k++)
			keys[n++] = app->pages[k].path;
	}
	qsort(keys, n, sizeof(*keys), compare_keys);
	for (size_t i = 1; i < n; i++)
		if (!strcmp(keys[i - 1], keys[i])) {
			osal_free(keys);
			return false;
		}
	osal_free(keys);
	return true;
}

int apps_register(const struct apps_desc *const *items, size_t count)
{
	if (s_registered)
		return items == s_catalog.items && count == s_catalog.count ? 0 : -1;
	if (!apps_validate(&(struct apps_catalog){ items, count }, NULL))
		return -1;
	s_catalog = (struct apps_catalog){ items, count };
	s_registered = true;
	return 0;
}

bool apps_present(const struct apps_desc *app)
{
	return app && (!app->only_with || dc_has_value(app->only_with));
}

const struct apps_desc *apps_find(const struct apps_catalog *catalog, const char *name)
{
	for (size_t i = 0; catalog && name && i < catalog->count; i++)
		if (!strcmp(name, catalog->items[i]->name))
			return apps_present(catalog->items[i]) ? catalog->items[i] : NULL;
	return NULL;
}

const struct apps_desc *apps_lookup(const char *name)
{
	return apps_find(apps_catalog(), name);
}

const struct apps_page *apps_page_find(const struct apps_desc *app, const char *name)
{
	for (size_t i = 0; app && name && i < app->npages; i++)
		if (!strcmp(name, app->pages[i].name))
			return &app->pages[i];
	return NULL;
}

const struct apps_page *apps_resolve(const struct apps_desc *app, int root)
{
	const char *name;

	if (!app || !app->pages || !app->npages || (app->flags & APP_UNAVAILABLE) ||
	    (root && (app->flags & APP_NO_ROOT)))
		return NULL;
	name = root && app->root_page ? app->root_page : app->home;
	return name ? apps_page_find(app, name) : app->pages;
}

const struct dc_topic **apps_topic_table(size_t *count)
{
	const struct apps_catalog *catalog = apps_catalog();
	const struct dc_topic **table;
	size_t n = dc_topic_count;

	if (!count || !apps_validate(catalog, NULL))
		return NULL;
	for (size_t i = 0; i < catalog->count; i++) {
		const struct apps_desc *app = catalog->items[i];

		if (app->ntopics >= SIZE_MAX / sizeof(*table) - n)
			return NULL;
		n += app->ntopics + !!app->events;
	}
	table = osal_malloc(n * sizeof(*table));
	if (table == NULL)
		return NULL;
	n = 0;
	for (size_t i = 0; i < dc_topic_count; i++)
		table[n++] = dc_topics[i];
	for (size_t i = 0; i < catalog->count; i++) {
		const struct apps_desc *a = catalog->items[i];

		for (size_t k = 0; k < a->ntopics; k++)
			table[n++] = a->topics[k];
		if (a->events)
			table[n++] = a->events;
	}
	*count = n;
	return table;
}
