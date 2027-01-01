/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Text inside the gui: our own text file format, language packs, templates and their filters,
 * and labels bound to templates (gui/include/gui/text.h). Private to the gui; on the gui thread.
 */
#ifndef GUI_TEXT_TEXT_H
#define GUI_TEXT_TEXT_H

#include "lvgl.h"

void text_resume(void);

/* Advance the byte cursor using the same encoding as label layout. */
uint32_t text_next(const char *s, uint32_t *offset);

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define ARRAY_LEN(a) (sizeof(a) / sizeof((a)[0]))

/* ---------------------------------------------------------------- our text format */

/*
 * "key = value" lines, "[section]" lines, "#" comments, UTF-8. Keys and values are trimmed;
 * in values "\n", "\t" and "\\" are escapes.
 */
struct kv_handler {
	/* section is "" before the first [section] line */
	void (*pair)(void *user, const char *section, const char *key, const char *value, int line);
	/* A line that is neither a pair, a section nor a comment; may be NULL */
	void (*error)(void *user, int line, const char *text);
};

/* Parse text in place; returns the number of malformed lines */
int kv_parse(char *text, const struct kv_handler *h, void *user);

/*
 * Read a whole file through LVGL's file system, "S:lang/en.txt", with a 0 byte appended; to be
 * freed with lv_free(). NULL if it cannot be read. size, if not NULL, gets its length.
 */
char *text_read_file(const char *path, size_t *size);
/* For the tests: how many times text_read_file() was called. */
unsigned int text_file_reads(void);

/* ---------------------------------------------------------------- language packs */

struct lang_entry {
	const char *key;
	const char *value;
	int line;
};

struct lang_pack {
	/* The file; keys and values point into it */
	char *buf;
	/* Sorted by key, one entry per key: a key given twice keeps its last value */
	struct lang_entry *e;
	size_t n;
};

/* A pack from text, which is copied; NULL if memory ran out */
struct lang_pack *lang_pack_parse(const char *text);
/* NULL if the file cannot be read or memory ran out */
struct lang_pack *lang_pack_load(const char *path);
/* The value of key, NULL if the pack has none */
const char *lang_pack_get(const struct lang_pack *p, const char *key);
void lang_pack_free(struct lang_pack *p);

/* "one" or "other" for n in a language */
const char *lang_plural(const char *lang, int64_t n);

/* ---------------------------------------------------------------- the language in use */

/*
 * Start following settings/locale.language; after the subjects are registered (bind_init()).
 * Called again, it picks up a subject of that name registered since, as the tests do.
 */
void text_init(void);
/*
 * The watch face's package directory, "S:faces/modular/", whose lang/ comes first in lookups;
 * NULL for none
 */
void text_set_face_dir(const char *dir);
/* Use another language, "zh"; NULL or "" keeps the one there is */
void text_set_language(const char *lang);
const char *text_language(void);
/*
 * The value of key, or NULL if no pack has it. The packs, in order: the watch face's and the
 * system's in the language in use, then the same two in English, the fallback.
 */
const char *text_lookup(const char *key);
/* Bumped whenever the language or the packs change; every bound label observes it */
lv_subject_t *text_version(void);
/*
 * While text_version() is bumped: whether only the watch face's packs changed, the language the
 * same, as when another face is put on or drawn for a picture
 */
bool text_version_face_only(void);

/* ---------------------------------------------------------------- templates */

#define TPL_MAX_FILTERS 3
#define TPL_ARG_MAX	24

/* What a template depends on besides the subjects it names */
#define TPL_DEP_NOW    (1u << 0) /* the current time, for "ago" */
#define TPL_DEP_HOUR12 (1u << 1) /* the 12 hour setting, for "hour", "ampm" and "clock" */
/* No dependency: a space before the value goes where that begins with a word of Chinese */
#define TPL_JOINS (1u << 2)

struct text_filter;

struct tpl_filter {
	const struct text_filter *def;
	char arg[2][TPL_ARG_MAX];
};

struct tpl_seg {
	/* Literal text, or NULL for a reference to a value */
	char *text;
	/* The referenced subject; NULL for the local value {n} */
	lv_subject_t *subj;
	uint8_t width;
	bool zero;
	uint8_t nfilters;
	struct tpl_filter f[TPL_MAX_FILTERS];
};

struct tpl {
	struct tpl_seg *seg;
	size_t n;
	unsigned int deps;
};

/* A value on its way through a template's filters */
struct tval {
	bool str;
	int64_t i;
	char s[160];
};

struct text_filter {
	const char *name;
	uint8_t nargs;
	unsigned int deps;
	void (*fn)(struct tval *v, const struct tpl_filter *f, int depth);
};

/*
 * Compile src. Names are subjects, looked up as XML looks up those of bind: in the
 * component's own, then every page's; component NULL for only every page's. "n" is the local
 * value that plural and "ago" entries are rendered with. On error a reason is written to err,
 * if not NULL, and -1 returned; t then holds nothing.
 */
int tpl_compile(struct tpl *t, const char *src, const char *component, char *err, size_t err_size);
/* Render into buf, always terminated; returns the length. depth: see tpl_render_string(). */
size_t tpl_render(const struct tpl *t, int64_t n, char *buf, size_t size, int depth);
void tpl_free(struct tpl *t);
/* The distinct subjects a template uses, at most max of them */
size_t tpl_subjects(const struct tpl *t, lv_subject_t **out, size_t max);
/*
 * Compile and render src at once, with every page's subjects, for entries rendered with a
 * local value; depth counts how many entries deep this is, which stops entries that name each
 * other. A src that does not compile is shown as it is.
 */
void tpl_render_string(const char *src, int64_t n, char *buf, size_t size, int depth);

/* The filter called name, NULL if there is none */
const struct text_filter *text_filter_find(const char *name);
/* Subjects filters read: time/clock.epoch and settings/locale.hour12; NULL if there are none */
lv_subject_t *text_now_subject(void);
lv_subject_t *text_hour12_subject(void);

/* ---------------------------------------------------------------- bound labels */

/*
 * gui_text_bind() for a label built from a component's XML: the template's names may also be
 * the component's own subjects. component is copied; NULL is gui_text_bind().
 */
int text_bind_in(lv_obj_t *label, const char *text, const char *component);

/*
 * Let a label show a subject's value as lv_label_bind_text() would, through the same text path
 * as every bound label: an INT subject with format, "%d" if NULL, a STRING or POINTER subject
 * as a string with format, "%s" if NULL. Unlike a template, an empty value keeps the label
 * shown. -1 for another subject type, or if memory ran out.
 */
int text_bind_value(lv_obj_t *label, lv_subject_t *subject, const char *format);

/*
 * The lines of normalized text as label shows them: copied to buf with a line feed at each
 * break when the label wraps (long mode wrap, laid out at a width, not as wide as its text)
 * and the text has CJK, Hangul or emoji (lb_layout(), widths from the label's font and letter
 * space); otherwise copied unchanged, for LVGL to break. Returns the length written; buf is
 * always terminated.
 */
size_t text_lines(lv_obj_t *label, const char *text, char *buf, size_t size);

#endif /* GUI_TEXT_TEXT_H */
