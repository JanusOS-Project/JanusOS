/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The font catalog's layout, shared by the parser (catalog.c) and the resolver (resolve.c).
 */
#ifndef GUI_FONTS_CATALOG_H
#define GUI_FONTS_CATALOG_H

#include "fonts/fonts.h"

/* No family, file or style */
#define FONTS_NONE 0xFFu

/* The strings one catalog can hold at most: ids, display names, paths, style and language
 * names, each with its NUL */
#define FONTS_POOL                                                                                 \
	(FONTS_FAMILIES * (FONTS_NAME + FONTS_LABEL) + FONTS_FAMILIES * FONTS_FILES * FONTS_PATH + \
	 FONTS_STYLES * FONTS_NAME + (FONTS_OVERRIDES + FONTS_PACKS) * FONTS_NAME)

/* What a style, or a language's settings for it, sets */
enum {
	FONTS_SET_WEIGHT = 1u << 0,
	FONTS_SET_SIZE = 1u << 1,
	FONTS_SET_LINE = 1u << 2,
	FONTS_SET_SPACING = 1u << 3,
	FONTS_SET_TNUM = 1u << 4,
};

struct fonts_values {
	uint16_t weight;
	uint16_t size;
	uint16_t line_height;
	int16_t letter_spacing;
	bool tnum;
	uint8_t set;
};

/* Strings are offsets into the catalog's pool */
struct fonts_file_entry {
	uint16_t path;
	uint16_t weight;
	uint16_t scripts;
	bool tnum;
};

struct fonts_family_entry {
	uint16_t id;
	uint16_t label;
	/* Its files are files[first] to files[first + count - 1] */
	uint8_t first;
	uint8_t count;
	/* Any file covers Zsym: an icon family, never part of a text list */
	bool symbol;
};

struct fonts_style_entry {
	uint16_t name;
	struct fonts_values values;
};

struct fonts_override_entry {
	uint16_t lang;
	uint8_t style;
	struct fonts_values values;
};

struct fonts_lang_entry {
	uint16_t code;
	uint8_t count;
	uint8_t scripts[FONTS_SCRIPTS];
};

struct fonts_catalog {
	struct fonts_memory mem;
	uint32_t revision;
	/* The family of each script, FONTS_NONE for none */
	uint8_t stack[FONTS_SCRIPTS];
	/* The default script order */
	uint8_t order[FONTS_SCRIPTS];
	uint8_t order_count;
	uint8_t family_count;
	uint8_t file_count;
	uint8_t style_count;
	uint8_t override_count;
	uint8_t lang_count;
	struct fonts_family_entry families[FONTS_FAMILIES];
	struct fonts_file_entry files[FONTS_FAMILIES * FONTS_FILES];
	struct fonts_style_entry styles[FONTS_STYLES];
	struct fonts_override_entry overrides[FONTS_OVERRIDES];
	struct fonts_lang_entry langs[FONTS_PACKS];
	size_t pool_used;
	char pool[];
};

static inline const char *fonts_str(const struct fonts_catalog *c, uint16_t at)
{
	return c->pool + at;
}

#endif /* GUI_FONTS_CATALOG_H */
