// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Asynchronous watch face catalog: enumerates merged /user over /sys face
 * directories and stages each face.txt on the resource worker, then parses
 * and publishes the sorted list atomically on the GUI thread.
 */
#include "watchface/catalog.h"

#include "gui/preload.h"
#include "osal/log.h"
#include "resources/path.h"
#include "text/text.h"

#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

LOG_MODULE_DECLARE(gui, CONFIG_JANUS_GUI_LOG_LEVEL);

/* ---------------------------------------------------------------- face.txt */

static void meta_error(struct face_meta *m, int line, const char *what, const char *value)
{
	LOG_INF("face: %sface.txt:%d: %s \"%s\"", m->dir, line, what, value);
	m->bad = true;
}

/*
 * The items of a list "a, b, c", trimmed, each called with fn; stops at max of them, and then
 * says the list is too long by returning false.
 */
static bool each_item(const char *list, size_t max, void (*fn)(void *user, const char *item),
		      void *user)
{
	char item[WF_NAME_LEN];
	size_t k = 0;

	while (*list) {
		const char *next = list + strcspn(list, ",");
		const char *end = next;

		while (*list == ' ')
			list++;
		while (end > list && end[-1] == ' ')
			end--;
		if (k++ == max)
			return false;
		lv_snprintf(item, sizeof(item), "%.*s", (int)(end - list), list);
		fn(user, item);
		list = *next == ',' ? next + 1 : next;
	}
	return true;
}

static void count_item(void *user, const char *item)
{
	LV_UNUSED(item);
	(*(size_t *)user)++;
}

struct slot_ctx {
	struct face_meta *m;
	unsigned int i;
	int line;
};

static void slot_thing(void *user, const char *item)
{
	struct slot_ctx *c = user;
	int k = complication_thing(item);

	if (k < 0) {
		meta_error(c->m, c->line, "no thing", item);
		return;
	}
	c->m->slot[c->i].thing[c->m->slot[c->i].nthing++] = k;
}

static bool parse_color(const char *v, lv_color_t *out)
{
	char *end;
	unsigned long n;

	if (v[0] == '#')
		v++;
	else if (v[0] == '0' && (v[1] == 'x' || v[1] == 'X'))
		v += 2;
	n = strtoul(v, &end, 16);
	if (end == v || *end != '\0' || n > 0xFFFFFF)
		return false;
	*out = lv_color_hex((uint32_t)n);
	return true;
}

/* color, color.below.N or color.charging of [thing.<id>]; thing k */
static void thing_pair(struct face_meta *m, int k, const char *key, const char *value, int line)
{
	struct wf_look *look = &m->look[k];
	lv_color_t color;
	char *end;
	long below;
	size_t i;

	if (!parse_color(value, &color)) {
		meta_error(m, line, "not a colour", value);
		return;
	}
	if (strcmp(key, "color") == 0) {
		look->color = color;
	} else if (strcmp(key, "color.charging") == 0) {
		if (!complication_is_battery(k)) {
			meta_error(m, line, "only the battery charges, not", key);
			return;
		}
		look->has_charging = true;
		look->charging = color;
	} else if (strncmp(key, "color.below.", 12) == 0) {
		below = strtol(key + 12, &end, 10);
		if (end == key + 12 || *end != '\0') {
			meta_error(m, line, "no number in", key);
			return;
		}
		if (!complication_has_ring(k)) {
			meta_error(m, line, "a band of a thing without a ring", key);
			return;
		}
		if (look->nband == WF_MAX_BANDS) {
			meta_error(m, line, "too many bands", key);
			return;
		}
		/* Into place from low to high, the lowest band a value is below being the one */
		for (i = look->nband; i > 0 && look->band[i - 1].below > below; i--)
			look->band[i] = look->band[i - 1];
		look->band[i].below = (int32_t)below;
		look->band[i].color = color;
		look->nband++;
	}
}

/* name, name.<language>, order: what the picker shows */
static void top_pair(struct face_meta *m, const char *key, const char *value)
{
	const char *lang = text_language();

	if (strcmp(key, "name") == 0 && !m->title_in_lang) {
		lv_snprintf(m->title, sizeof(m->title), "%s", value);
	} else if (lang && strncmp(key, "name.", 5) == 0 && strcmp(key + 5, lang) == 0) {
		lv_snprintf(m->title, sizeof(m->title), "%s", value);
		m->title_in_lang = true;
	} else if (strcmp(key, "order") == 0) {
		m->order = atoi(value);
	}
}

static void meta_pair(void *user, const char *section, const char *key, const char *value, int line)
{
	struct face_meta *m = user;
	struct slot_ctx sc;
	unsigned int i;
	size_t n = 0;
	int k;

	if (section[0] == '\0') {
		top_pair(m, key, value);
	} else if (strncmp(section, "thing.", 6) == 0) {
		k = complication_thing(section + 6);
		if (k < 0)
			meta_error(m, line, "no thing", section + 6);
		else
			thing_pair(m, k, key, value, line);
	} else if (sscanf(section, "option.%u", &i) == 1) {
		if (i >= WF_MAX_OPTIONS) {
			meta_error(m, line, "too many options", section);
			return;
		}
		if (i >= m->noption)
			m->noption = i + 1;
		if (strcmp(key, "values") == 0) {
			if (!each_item(value, 255, count_item, &n))
				meta_error(m, line, "too many values", value);
			m->nvalue[i] = n;
		}
	} else if (sscanf(section, "slot.%u", &i) == 1) {
		if (i >= WF_MAX_SLOTS) {
			meta_error(m, line, "too many slots", section);
			return;
		}
		if (i >= m->nslot)
			m->nslot = i + 1;
		if (strcmp(key, "default") == 0) {
			m->slot[i].def = complication_thing(value);
			if (m->slot[i].def < 0)
				meta_error(m, line, "no thing", value);
		} else if (strcmp(key, "things") == 0) {
			sc = (struct slot_ctx){ m, i, line };
			m->slot[i].nthing = 0;
			if (!each_item(value, WF_MAX_THINGS, slot_thing, &sc))
				meta_error(m, line, "too many things", value);
		}
	}
	/* Other keys are the picker's and the editor's, or of a later format */
}

static void meta_bad_line(void *user, int line, const char *text)
{
	meta_error(user, line, "not a line of face.txt", text);
}

/* The default face's slots show nothing until face.txt says, and every thing may be chosen */
static void meta_init(struct face_meta *m, const char *name)
{
	memset(m, 0, sizeof(*m));
	lv_snprintf(m->name, sizeof(m->name), "%s", name);
	lv_snprintf(m->title, sizeof(m->title), "%s", name);
	m->order = INT_MAX;
	lv_snprintf(m->dir, sizeof(m->dir), "S:faces/%s/", name);
	for (size_t k = 0; k < WF_MAX_THINGS; k++)
		m->look[k].color = lv_color_white();
	for (size_t i = 0; i < WF_MAX_SLOTS; i++)
		m->slot[i].def = complication_thing("none");
}

/* Every thing a slot whose face.txt has no "things =" may show */
static void meta_finish(struct face_meta *m)
{
	for (size_t i = 0; i < m->nslot; i++) {
		bool listed = m->slot[i].nthing == 0;

		if (listed) {
			for (size_t k = 0; k < complication_things(); k++)
				m->slot[i].thing[m->slot[i].nthing++] = (int)k;
		}
		for (size_t j = 0; j < m->slot[i].nthing && !listed; j++)
			listed = m->slot[i].thing[j] == m->slot[i].def;
		if (!listed) {
			LOG_INF("face: %sface.txt: slot %u may not show its default", m->dir,
				(unsigned int)i);
			m->bad = true;
		}
	}
}

/* A name is a directory of S:faces/, nothing hidden, above or below it.
 * "use" is the key of the face in use, beside each face's record by its name (store.c). */
bool face_name_ok(const char *name)
{
	return name != NULL && name[0] != '\0' && name[0] != '.' && strchr(name, '/') == NULL &&
	       strlen(name) < WF_NAME_LEN && strcmp(name, "use") != 0;
}

bool face_meta_parse(struct face_meta *m, const char *name, char *text)
{
	static const struct kv_handler h = { .pair = meta_pair, .error = meta_bad_line };

	if (!face_name_ok(name)) {
		LOG_INF("face: no face can be called \"%s\"", name ? name : "");
		return false;
	}
	meta_init(m, name);
	kv_parse(text, &h, m);
	meta_finish(m);
	return !m->bad;
}

bool face_meta_parse_staged(struct face_meta *m, const char *name, const void *owner)
{
	size_t len = 0;
	const char *data = gui_preload_data(owner, &len);
	char *copy;
	bool ok;

	if (!data || !face_name_ok(name))
		return false;
	copy = lv_malloc(len + 1);
	if (copy == NULL)
		return false;
	memcpy(copy, data, len);
	copy[len] = '\0';
	ok = face_meta_parse(m, name, copy);
	lv_free(copy);
	return ok;
}

/* ---------------------------------------------------------------- catalog state */

struct listed {
	struct gui_face_info info;
	struct face_meta meta;
	int order;
};

enum load_phase {
	LOAD_IDLE,
	LOAD_DIR,
	LOAD_FILES,
};

/* Published catalog: replaced atomically only after a complete load succeeds. */
static struct listed *s_list;
static size_t s_nlist;
static bool s_loaded;
static char s_lang[16];
static unsigned int s_rev;
static unsigned int s_reads;

/* In-flight staging state. s_cursor borrows from s_dir_owner until release. */
static enum load_phase s_phase;
static char s_pending_lang[16];
static unsigned int s_pending_rev;
static const struct gui_folder *s_cursor;
static struct listed *s_next;
static size_t s_nnext;
static int s_dir_owner;
static int s_file_owner;

static const char *current_lang(void)
{
	const char *lang = text_language();

	return lang ? lang : "";
}

/* Insert m into *list[0..*n), deduplicated by name and ordered by order then name.
 * Returns false on allocation failure, leaving *list valid for cleanup. */
static bool insert_into(struct listed **list, size_t *n, const struct face_meta *m)
{
	struct listed *l;
	size_t i;

	for (i = 0; i < *n; i++) {
		if (strcmp((*list)[i].info.name, m->name) == 0)
			return true;
	}
	l = lv_realloc(*list, (*n + 1) * sizeof(*l));
	if (l == NULL)
		return false;
	*list = l;
	i = *n;
	while (i > 0 && (l[i - 1].order > m->order ||
			 (l[i - 1].order == m->order && strcmp(l[i - 1].info.name, m->name) > 0)))
		i--;
	memmove(&l[i + 1], &l[i], (*n - i) * sizeof(*l));
	lv_snprintf(l[i].info.name, sizeof(l[i].info.name), "%s", m->name);
	lv_snprintf(l[i].info.title, sizeof(l[i].info.title), "%s", m->title);
	l[i].meta = *m;
	l[i].order = m->order;
	(*n)++;
	return true;
}

void catalog_cancel(void)
{
	s_cursor = NULL;
	gui_preload_release(&s_file_owner);
	gui_preload_release(&s_dir_owner);
	lv_free(s_next);
	s_next = NULL;
	s_nnext = 0;
	s_phase = LOAD_IDLE;
}

bool catalog_ready(void)
{
	return s_loaded;
}

bool catalog_current(void)
{
	return s_loaded && s_rev == resource_revision() && strcmp(s_lang, current_lang()) == 0;
}

size_t catalog_count(void)
{
	return s_nlist;
}

const struct gui_face_info *catalog_at(size_t index)
{
	return index < s_nlist ? &s_list[index].info : NULL;
}

const struct face_meta *catalog_meta(const char *name)
{
	if (!s_loaded || !name)
		return NULL;
	for (size_t i = 0; i < s_nlist; i++) {
		if (strcmp(s_list[i].info.name, name) == 0)
			return &s_list[i].meta;
	}
	return NULL;
}

bool catalog_contains(const char *name)
{
	return catalog_meta(name) != NULL;
}

unsigned int catalog_reads(void)
{
	return s_reads;
}

/* Parse the staged face.txt held by s_file_owner and append to s_next.
 * Returns 0 on success or permanently invalid face.txt, -1 on allocation failure. */
static int consume_staged(const char *name)
{
	size_t len = 0;
	const char *data = gui_preload_data(&s_file_owner, &len);
	struct face_meta *meta;
	char *copy;
	bool ok;

	if (!data) {
		gui_preload_release(&s_file_owner);
		return 0;
	}
	copy = lv_malloc(len + 1);
	meta = lv_malloc(sizeof(*meta));
	if (!copy || !meta) {
		lv_free(copy);
		lv_free(meta);
		return -1;
	}
	memcpy(copy, data, len);
	copy[len] = '\0';
	gui_preload_release(&s_file_owner);
	ok = face_meta_parse(meta, name, copy);
	lv_free(copy);
	if (ok && !insert_into(&s_next, &s_nnext, meta)) {
		lv_free(meta);
		return -1;
	}
	lv_free(meta);
	return 0;
}

int catalog_load(void)
{
	unsigned int rev = resource_revision();
	const char *lang = current_lang();
	const struct gui_folder *folders = NULL;
	char path[WF_PATH_LEN];
	enum gui_load state;

	if (s_loaded && s_rev == rev && strcmp(s_lang, lang) == 0) {
		if (s_phase != LOAD_IDLE)
			catalog_cancel();
		return 0;
	}
	if (s_phase != LOAD_IDLE && (s_pending_rev != rev || strcmp(s_pending_lang, lang) != 0))
		catalog_cancel();

	if (s_phase == LOAD_IDLE) {
		s_pending_rev = rev;
		lv_snprintf(s_pending_lang, sizeof(s_pending_lang), "%s", lang);
		s_phase = LOAD_DIR;
	}

	if (s_phase == LOAD_DIR) {
		state = gui_preload_folders(&s_dir_owner, "S:faces", &folders);
		if (state == GUI_LOADING)
			return -1;
		if (state == GUI_LOAD_FAILED) {
			/* No worker slot available right now; retry on the next turn. */
			if (!gui_preload_error(&s_dir_owner, NULL))
				return -1;
			catalog_cancel();
			return 0;
		}
		s_reads++;
		s_cursor = folders;
		s_phase = LOAD_FILES;
	}

	while (s_cursor != NULL) {
		if (!face_name_ok(s_cursor->name)) {
			s_cursor = s_cursor->next;
			continue;
		}
		lv_snprintf(path, sizeof(path), "S:faces/%s/face.txt", s_cursor->name);
		state = gui_preload(&s_file_owner, path);
		if (state == GUI_LOADING)
			return -1;
		if (state == GUI_LOAD_FAILED) {
			/* No worker slot available; keep s_cursor and retry next turn. */
			if (!gui_preload_error(&s_file_owner, NULL))
				return -1;
			LOG_ERR("face: cannot read %s", path);
			gui_preload_release(&s_file_owner);
			s_cursor = s_cursor->next;
			if (s_cursor != NULL)
				return -1;
			break;
		}
		if (consume_staged(s_cursor->name) < 0) {
			/* Memory failure: keep the previous published list and retry later. */
			catalog_cancel();
			return 0;
		}
		s_cursor = s_cursor->next;
		if (s_cursor != NULL)
			return -1;
	}

	/* All entries parsed: release directory lease and publish atomically. */
	s_cursor = NULL;
	gui_preload_release(&s_dir_owner);
	lv_free(s_list);
	s_list = s_next;
	s_nlist = s_nnext;
	s_next = NULL;
	s_nnext = 0;
	s_loaded = true;
	s_rev = s_pending_rev;
	lv_snprintf(s_lang, sizeof(s_lang), "%s", s_pending_lang);
	s_phase = LOAD_IDLE;
	return 0;
}
