// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Language packs and the language in use.
 *
 * A lookup walks a stack of packs, built again whenever the language or the watch face
 * changes: the watch face's, then the system's (/sys/lang/), then the same two in English, the
 * fallback. A key nobody has shows as itself. Only the language in use and English are kept in
 * memory.
 */
#include "bind/bind.h"
#include "gui/text.h"
#include "loader/loader.h"
#include "text/text.h"

#include <stdlib.h>
#include <string.h>

#define FALLBACK_LANG "en"
/* Where the system's packs are: S:lang/<language>.txt */
#define SYSTEM_DIR "S:"
#define MAX_STACK  4
#define DIR_MAX	   96

static char s_lang[8] = FALLBACK_LANG;
static char s_face_dir[DIR_MAX];

static struct lang_pack *s_stack[MAX_STACK];
static size_t s_nstack;

static lv_subject_t *s_version;
/* The last bump of s_version was for the face's packs alone, in the same language */
static bool s_face_only;
/* gui_language_changes() */
static lv_subject_t *s_changes;
/* settings/locale.language, once text_init() found it, and our observer on it */
static lv_subject_t *s_lang_subj;
static lv_observer_t *s_lang_obs;

/* ---------------------------------------------------------------- packs */

struct parse_ctx {
	struct lang_pack *p;
	size_t cap;
	bool oom;
};

static void on_pair(void *user, const char *section, const char *key, const char *value, int line)
{
	struct parse_ctx *c = user;
	struct lang_entry *e;

	LV_UNUSED(section);
	if (c->oom)
		return;
	if (c->p->n == c->cap) {
		size_t cap = c->cap ? c->cap * 2 : 64;

		e = lv_realloc(c->p->e, cap * sizeof(*e));
		if (e == NULL) {
			c->oom = true;
			return;
		}
		c->p->e = e;
		c->cap = cap;
	}
	e = &c->p->e[c->p->n++];
	e->key = key;
	e->value = value;
	e->line = line;
}

static void on_error(void *user, int line, const char *text)
{
	LV_UNUSED(user);
	LV_LOG_WARN("language pack line %d is not \"key = value\": %s", line, text);
}

/* By key, and a key given twice by line, so that the last one can be kept */
static int entry_cmp(const void *a, const void *b)
{
	const struct lang_entry *x = a, *y = b;
	int c = strcmp(x->key, y->key);

	return c ? c : x->line - y->line;
}

/* Takes buf over: it is freed with the pack, or at once if there is none */
static struct lang_pack *pack_from_buf(char *buf)
{
	static const struct kv_handler h = { .pair = on_pair, .error = on_error };
	struct parse_ctx c = { 0 };
	size_t out = 0;

	c.p = lv_malloc_zeroed(sizeof(*c.p));
	if (c.p == NULL) {
		lv_free(buf);
		return NULL;
	}
	c.p->buf = buf;
	kv_parse(buf, &h, &c);
	if (c.oom) {
		lang_pack_free(c.p);
		return NULL;
	}
	if (c.p->n > 0)
		qsort(c.p->e, c.p->n, sizeof(*c.p->e), entry_cmp);
	for (size_t i = 0; i < c.p->n; i++) {
		/* The next entry has the same key: it came later and wins */
		if (i + 1 < c.p->n && strcmp(c.p->e[i].key, c.p->e[i + 1].key) == 0)
			continue;
		c.p->e[out++] = c.p->e[i];
	}
	c.p->n = out;
	return c.p;
}

struct lang_pack *lang_pack_parse(const char *text)
{
	size_t len = strlen(text);
	char *buf = lv_malloc(len + 1);

	if (buf == NULL)
		return NULL;
	memcpy(buf, text, len + 1);
	return pack_from_buf(buf);
}

struct lang_pack *lang_pack_load(const char *path)
{
	char *buf = text_read_file(path, NULL);

	return buf ? pack_from_buf(buf) : NULL;
}

const char *lang_pack_get(const struct lang_pack *p, const char *key)
{
	size_t lo = 0, hi = p->n;

	while (lo < hi) {
		size_t mid = (lo + hi) / 2;
		int c = strcmp(key, p->e[mid].key);

		if (c == 0)
			return p->e[mid].value;
		if (c < 0)
			hi = mid;
		else
			lo = mid + 1;
	}
	return NULL;
}

void lang_pack_free(struct lang_pack *p)
{
	if (p == NULL)
		return;
	lv_free(p->buf);
	lv_free(p->e);
	lv_free(p);
}

const char *lang_plural(const char *lang, int64_t n)
{
	/* No plural forms in Chinese, Japanese and Korean */
	if (strncmp(lang, "zh", 2) == 0 || strncmp(lang, "ja", 2) == 0 ||
	    strncmp(lang, "ko", 2) == 0)
		return "other";
	/* French counts 0 as singular */
	if (strncmp(lang, "fr", 2) == 0)
		return n == 0 || n == 1 ? "one" : "other";
	return n == 1 ? "one" : "other";
}

/* ---------------------------------------------------------------- the stack */

/* dir's pack of lang, if there is one: a missing pack is no error, the next one has the key */
static void push_pack(const char *dir, const char *lang)
{
	char path[DIR_MAX + 32];
	struct lang_pack *p;

	if (dir[0] == '\0' || s_nstack == MAX_STACK)
		return;
	lv_snprintf(path, sizeof(path), "%slang/%s.txt", dir, lang);
	p = lang_pack_load(path);
	if (p)
		s_stack[s_nstack++] = p;
}

static void rebuild(void)
{
	for (size_t i = 0; i < s_nstack; i++)
		lang_pack_free(s_stack[i]);
	s_nstack = 0;

	push_pack(s_face_dir, s_lang);
	push_pack(SYSTEM_DIR, s_lang);
	if (strcmp(s_lang, FALLBACK_LANG) != 0) {
		push_pack(s_face_dir, FALLBACK_LANG);
		push_pack(SYSTEM_DIR, FALLBACK_LANG);
	}

	/* Every bound label compiles its template again, maybe naming other subjects now */
	if (text_version())
		lv_subject_set_int(s_version, lv_subject_get_int(s_version) + 1);
	/* and their topics follow: those named now subscribed to, those no more let go */
	bind_sync();
}

/* settings/locale.language changed */
static void on_language(lv_observer_t *o, lv_subject_t *s)
{
	LV_UNUSED(o);
	text_set_language(lv_subject_get_string(s));
}

void text_init(void)
{
	lv_subject_t *lang = loader_subject_find(NULL, "settings/locale.language");

	if (s_nstack == 0)
		rebuild();
	if (lang == NULL || lang == s_lang_subj || lang->type != LV_SUBJECT_TYPE_STRING)
		return;
	if (s_lang_obs)
		lv_observer_remove(s_lang_obs);
	s_lang_subj = lang;
	/* Kept for good, and so is the subscription to settings/locale it makes bind_sync() keep */
	s_lang_obs = lv_subject_add_observer(lang, on_language, NULL);
}

void text_set_face_dir(const char *dir)
{
	if (strcmp(s_face_dir, dir ? dir : "") == 0)
		return;
	lv_snprintf(s_face_dir, sizeof(s_face_dir), "%s", dir ? dir : "");
	s_face_only = true;
	rebuild();
	s_face_only = false;
}

bool text_version_face_only(void)
{
	return s_face_only;
}

void text_set_language(const char *lang)
{
	/* An empty setting, as before settings/locale is first delivered, keeps the language */
	if (lang == NULL || lang[0] == '\0' || strcmp(lang, s_lang) == 0)
		return;
	lv_snprintf(s_lang, sizeof(s_lang), "%s", lang);
	rebuild();
	if (gui_language_changes())
		lv_subject_set_int(s_changes, lv_subject_get_int(s_changes) + 1);
}

lv_subject_t *gui_language_changes(void)
{
	if (!s_changes)
		s_changes = lv_subject_create(LV_SUBJECT_TYPE_INT);
	return s_changes;
}

const char *text_language(void)
{
	return s_lang;
}

const char *text_lookup(const char *key)
{
	for (size_t i = 0; i < s_nstack; i++) {
		const char *v = lang_pack_get(s_stack[i], key);

		if (v)
			return v;
	}
	return NULL;
}

const char *gui_tr(const char *key)
{
	const char *v = text_lookup(key);

	return v ? v : key;
}

lv_subject_t *text_version(void)
{
	if (!s_version)
		s_version = lv_subject_create(LV_SUBJECT_TYPE_INT);
	return s_version;
}
