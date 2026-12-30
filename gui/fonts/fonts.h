/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The font catalog and its resolver (docs/architecture/text-fonts.md): font families, the
 * script stack, the text styles and each language's scripts, read from buffers the caller
 * passes into an immutable catalog, which maps a text style, or a family, weight and size, to
 * the ordered list of font files that draw it. Pure: no LVGL, no Zephyr, no file I/O, and every
 * allocation through the caller's allocator, as the page reader (loader/source/) is.
 */
#ifndef GUI_FONTS_FONTS_H
#define GUI_FONTS_FONTS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * Limits. Input beyond any of them fails with FONTS_LIMIT at the line that crosses it.
 *
 * FONTS_SOURCES    sources of one catalog: a face's own families, /user, /sys
 * FONTS_FAMILIES   families of one catalog, after replacement
 * FONTS_FILES      files of one family, numbered file.0 to file.7
 * FONTS_STYLES     styles of styles.txt
 * FONTS_OVERRIDES  distinct (language, style) pairs with per-language settings in styles.txt
 * FONTS_PACKS      language packs, one per language
 * FONTS_LIST       entries of one resolved list
 * FONTS_NAME       bytes of a family id, style name or language code, its NUL included
 * FONTS_LABEL      bytes of a family's display name or a file name, its NUL included
 * FONTS_PATH       bytes of a file's path, "<source dir>/<family id>/<file>", its NUL included
 * FONTS_LINE       bytes of one line of family.txt, stack.txt or styles.txt, its line feed
 *                  excluded; a language pack's longer lines are passed over, as only its
 *                  lang.scripts is read
 * FONTS_TEXT       bytes of one input file, language packs included
 */
#define FONTS_SOURCES	3u
#define FONTS_FAMILIES	16u
#define FONTS_FILES	8u
#define FONTS_STYLES	24u
#define FONTS_OVERRIDES 32u
#define FONTS_PACKS	8u
#define FONTS_LIST	8u
#define FONTS_NAME	32u
#define FONTS_LABEL	64u
#define FONTS_PATH	128u
#define FONTS_LINE	1024u
#define FONTS_TEXT	65536u

/*
 * ISO 15924 scripts the catalog supports: seven text scripts, the icons (Zsym) and emoji
 * (Zsye). Zsye may stand in the default order and in lang.scripts; nothing maps it to a family
 * yet (an emoji source is to come), so it is skipped as any script without one.
 */
enum fonts_script {
	FONTS_LATN,
	FONTS_GREK,
	FONTS_CYRL,
	FONTS_HANS,
	FONTS_HANT,
	FONTS_JPAN,
	FONTS_KORE,
	FONTS_ZSYM,
	FONTS_ZSYE,
	FONTS_SCRIPTS,
};

enum fonts_error {
	FONTS_OK,
	/* A line that is not "key = value", a section or a NUL byte */
	FONTS_SYNTAX,
	/* A key the file may not have */
	FONTS_KEY,
	/* A value of the wrong form or out of range: a weight outside 100 to 900, say */
	FONTS_VALUE,
	/* A key, file, weight, family, script or language given twice */
	FONTS_DUPLICATE,
	/* A required key, file or input that is not there */
	FONTS_MISSING,
	/* A script outside the supported set, Zsym where text goes or the reverse, or Zsye given
	 * a family */
	FONTS_SCRIPT,
	/* A family no source has */
	FONTS_FAMILY,
	/* A style styles.txt does not define */
	FONTS_STYLE,
	/* A limit above exceeded */
	FONTS_LIMIT,
	/* The caller's allocator failed */
	FONTS_MEMORY,
};

/*
 * Where a failure is: the path the caller gave the input (or the request) and its line, from 1;
 * line 0 when the file as a whole is at fault, such as a required key it lacks. path is NULL
 * when no input is: a catalog without any stack.txt or styles.txt.
 */
struct fonts_diagnostic {
	enum fonts_error error;
	const char *path;
	uint32_t line;
};

/* The caller's allocator. The catalog holds a copy of it and frees itself with it. */
struct fonts_memory {
	void *(*alloc)(size_t size);
	void (*free)(void *ptr);
};

/* One input file: the bytes, not NUL-terminated, and the path diagnostics name it by */
struct fonts_text {
	const char *path;
	const char *bytes;
	size_t len;
};

/* A family's family.txt; id is the name of its directory, which stack.txt and pages use */
struct fonts_family_text {
	const char *id;
	struct fonts_text text;
};

/*
 * One source of a catalog. Its files' paths are "<dir>/<id>/<file>". stack and styles are NULL
 * when the source has none.
 */
struct fonts_source {
	const char *dir;
	const struct fonts_family_text *families;
	size_t family_count;
	const struct fonts_text *stack;
	const struct fonts_text *styles;
};

/* A language pack; only its lang.scripts is read */
struct fonts_pack {
	const char *lang;
	struct fonts_text text;
};

/*
 * What a catalog is built from. sources come first to last in precedence: a face's own, then
 * /user, then /sys. A family in an earlier source replaces the family of the same id in a later
 * one as a whole, its files never merged; the first source with a stack.txt, and the first with
 * a styles.txt, replace the later ones as a whole. Packs are the system's, one per language: a
 * watch face's pack takes the system pack's scripts. revision is the caller's, returned by
 * fonts_catalog_revision().
 */
struct fonts_input {
	const struct fonts_source *sources;
	size_t source_count;
	const struct fonts_pack *packs;
	size_t pack_count;
	uint32_t revision;
};

/*
 * A text style in a language (style set), or a family (style NULL) at a weight and size, with
 * tabular figures or not. size 0 keeps the style's. path and line say where the request comes
 * from, a page's declaration, and are copied into a failure's diagnostic.
 */
struct fonts_request {
	const char *lang;
	const char *style;
	const char *family;
	uint16_t weight;
	uint16_t size;
	bool tnum;
	const char *path;
	uint32_t line;
};

/* One font of a list: a path in the catalog, valid while it lives, and a size in pixels */
struct fonts_face {
	const char *path;
	uint16_t size;
};

/*
 * A resolved list and its style's spacing. line_height is the minimum line pitch in pixels, 0
 * for none; letter_spacing is in pixels. unmapped has the bit (1 << enum fonts_script) of each
 * script of the language's lang.scripts that has no family: the caller logs those and goes on.
 */
struct fonts_result {
	struct fonts_face faces[FONTS_LIST];
	uint8_t count;
	uint16_t line_height;
	int16_t letter_spacing;
	uint16_t unmapped;
};

struct fonts_catalog;

/*
 * Build a catalog. No input buffer is kept. On failure return NULL with the reason, path and
 * line in *diagnostic, every partial allocation freed.
 */
struct fonts_catalog *fonts_catalog_build(const struct fonts_input *input,
					  const struct fonts_memory *mem,
					  struct fonts_diagnostic *diagnostic);

/* Free a catalog; NULL is ignored. Paths of results resolved from it die with it. */
void fonts_catalog_destroy(struct fonts_catalog *catalog);

/* The revision the catalog was built with */
uint32_t fonts_catalog_revision(const struct fonts_catalog *catalog);

/* The number of styles, and the name of style i in styles.txt order (NULL past the end) */
size_t fonts_style_count(const struct fonts_catalog *catalog);
const char *fonts_style_name(const struct fonts_catalog *catalog, size_t i);

/*
 * Resolve a request into an ordered list of files, with the style's line pitch and spacing:
 *
 * - A language's families are those of its lang.scripts in order, then those of the remaining
 *   default scripts of stack.txt; each family once, scripts without one skipped, and Zsym
 *   families never among them.
 * - A family request puts that family first and the language's families after it, unless it
 *   is a Zsym family, which stands alone.
 * - In each family the file of the nearest weight is taken, the lighter one on a tie.
 * - With tnum, each family's tnum file comes first, in family order, then the normal files.
 *
 * Return FONTS_OK, or the failure (an unknown style or family, a weight or size out of range,
 * a list longer than FONTS_LIST, no file at all) with the request's path and line in
 * *diagnostic. *result is cleared first.
 */
enum fonts_error fonts_resolve(const struct fonts_catalog *catalog,
			       const struct fonts_request *request, struct fonts_result *result,
			       struct fonts_diagnostic *diagnostic);

/* A failure in words */
const char *fonts_message(enum fonts_error error);

/* A script's ISO 15924 code, "Latn" for FONTS_LATN; NULL past FONTS_SCRIPTS */
const char *fonts_script_code(enum fonts_script script);

#endif /* GUI_FONTS_FONTS_H */
