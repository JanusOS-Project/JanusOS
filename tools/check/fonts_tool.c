// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The font resolver of gui/fonts/ on the host, for the font coverage check (tools/check/fonts.py),
 * which builds it with the host's C compiler: one implementation of the catalog for the watch and
 * for the check.
 *
 *   fonts_tool MANIFEST
 *
 * MANIFEST has one tab-separated instruction a line, the inputs first, in precedence order:
 *
 *   source DIR                           a source of families, its files at DIR/<id>/<file>
 *   family ID PATH FILE                  a family.txt of the last source, named PATH
 *   stack PATH FILE                      the last source's stack.txt
 *   styles PATH FILE                     the last source's styles.txt
 *   pack LANG PATH FILE                  a system language pack
 *
 * then the requests, the catalog built before the first:
 *
 *   all LANG                             every style in LANG
 *   resolve LANG ID WEIGHT SIZE TNUM PATH LINE
 *                                        a family request, TNUM 0 or 1, from PATH:LINE
 *
 * It prints a line for each list and each failure, tab-separated:
 *
 *   list LANG WHAT LINEHEIGHT UNMAPPED PATH SIZE [PATH SIZE]...
 *   error PATH LINE MESSAGE
 *
 * WHAT is the style, or PATH:LINE of a family request; UNMAPPED the scripts of the language's
 * lang.scripts without a family, separated by spaces, or "-". Exits 0, or 1 when the catalog
 * cannot be built, 2 on a malformed manifest or a file it cannot read.
 */
#include "fonts/fonts.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define FIELDS	   8
#define MAX_INPUTS 64

static struct fonts_family_text s_families[FONTS_SOURCES][FONTS_FAMILIES + 1];
static struct fonts_text s_stack[FONTS_SOURCES], s_styles[FONTS_SOURCES];
static struct fonts_source s_sources[FONTS_SOURCES];
static struct fonts_pack s_packs[FONTS_PACKS + 1];
static size_t s_source_count, s_pack_count;
/* Every string and file read, freed at the end */
static void *s_owned[4 * MAX_INPUTS];
static size_t s_owned_count;

static void *own(void *p)
{
	if (!p || s_owned_count == sizeof(s_owned) / sizeof(*s_owned)) {
		fprintf(stderr, "fonts_tool: out of memory or inputs\n");
		exit(2);
	}
	s_owned[s_owned_count++] = p;
	return p;
}

static char *copy(const char *s)
{
	size_t n = strlen(s) + 1;

	return memcpy(own(malloc(n)), s, n);
}

static struct fonts_text slurp(const char *path, const char *file)
{
	FILE *f = fopen(file, "rb");
	struct fonts_text t = { copy(path), NULL, 0 };
	long n = -1;

	if (f && !fseek(f, 0, SEEK_END))
		n = ftell(f);
	if (n < 0 || fseek(f, 0, SEEK_SET)) {
		fprintf(stderr, "fonts_tool: cannot read %s\n", file);
		exit(2);
	}
	t.bytes = own(malloc((size_t)n + 1));
	if (fread((char *)t.bytes, 1, (size_t)n, f) != (size_t)n) {
		fprintf(stderr, "fonts_tool: cannot read %s\n", file);
		exit(2);
	}
	t.len = (size_t)n;
	fclose(f);
	return t;
}

static void need(int got, int want, const char *what)
{
	if (got != want) {
		fprintf(stderr, "fonts_tool: %s takes %d fields\n", what, want - 1);
		exit(2);
	}
}

/* The last source, which family, stack and styles lines go to */
static size_t current(void)
{
	if (!s_source_count) {
		fprintf(stderr, "fonts_tool: no source before its files\n");
		exit(2);
	}
	return s_source_count - 1;
}

static void report(const struct fonts_diagnostic *d)
{
	printf("error\t%s\t%u\t%s\n", d->path ? d->path : "-", (unsigned int)d->line,
	       fonts_message(d->error));
}

static void list(const char *lang, const char *what, const struct fonts_result *r)
{
	bool any = false;

	printf("list\t%s\t%s\t%u\t", lang, what, r->line_height);
	for (unsigned int s = 0; s < FONTS_SCRIPTS; s++) {
		if (r->unmapped & (1u << s)) {
			printf("%s%s", any ? " " : "", fonts_script_code((enum fonts_script)s));
			any = true;
		}
	}
	printf("%s", any ? "" : "-");
	for (unsigned int i = 0; i < r->count; i++)
		printf("\t%s\t%u", r->faces[i].path, r->faces[i].size);
	printf("\n");
}

static void request(const struct fonts_catalog *c, struct fonts_request *q, const char *what)
{
	struct fonts_diagnostic d;
	struct fonts_result r;

	if (fonts_resolve(c, q, &r, &d) == FONTS_OK)
		list(q->lang, what, &r);
	else
		report(&d);
}

static struct fonts_catalog *build(void)
{
	static const struct fonts_memory mem = { malloc, free };
	struct fonts_diagnostic d;
	struct fonts_catalog *c;
	struct fonts_input in;

	for (size_t s = 0; s < s_source_count; s++) {
		s_sources[s].stack = s_stack[s].path ? &s_stack[s] : NULL;
		s_sources[s].styles = s_styles[s].path ? &s_styles[s] : NULL;
		s_sources[s].families = s_families[s];
	}
	in = (struct fonts_input){ s_sources, s_source_count, s_packs, s_pack_count, 1 };
	c = fonts_catalog_build(&in, &mem, &d);
	if (!c) {
		report(&d);
		exit(1);
	}
	return c;
}

int main(int argc, char **argv)
{
	struct fonts_catalog *c = NULL;
	char line[4096];
	FILE *f;

	f = argc == 2 ? fopen(argv[1], "r") : NULL;
	if (!f) {
		fprintf(stderr, "usage: fonts_tool MANIFEST\n");
		return 2;
	}
	while (fgets(line, sizeof(line), f)) {
		char *field[FIELDS];
		int n = 0;
		char *p = line;
		bool input;

		line[strcspn(line, "\n")] = '\0';
		while (n < FIELDS && p) {
			field[n++] = p;
			p = strchr(p, '\t');
			if (p)
				*p++ = '\0';
		}
		input = !strcmp(field[0], "source") || !strcmp(field[0], "family") ||
			!strcmp(field[0], "stack") || !strcmp(field[0], "styles") ||
			!strcmp(field[0], "pack");
		if (input && c) {
			fprintf(stderr, "fonts_tool: %s after a request\n", field[0]);
			return 2;
		}
		if (!strcmp(field[0], "source")) {
			need(n, 2, "source");
			if (s_source_count == FONTS_SOURCES) {
				fprintf(stderr, "fonts_tool: too many sources\n");
				return 2;
			}
			s_sources[s_source_count++].dir = copy(field[1]);
		} else if (!strcmp(field[0], "family")) {
			struct fonts_source *src;

			need(n, 4, "family");
			src = &s_sources[current()];
			if (src->family_count == FONTS_FAMILIES + 1) {
				fprintf(stderr, "fonts_tool: too many families\n");
				return 2;
			}
			s_families[current()][src->family_count++] =
				(struct fonts_family_text){ copy(field[1]),
							    slurp(field[2], field[3]) };
		} else if (!strcmp(field[0], "stack")) {
			need(n, 3, "stack");
			s_stack[current()] = slurp(field[1], field[2]);
		} else if (!strcmp(field[0], "styles")) {
			need(n, 3, "styles");
			s_styles[current()] = slurp(field[1], field[2]);
		} else if (!strcmp(field[0], "pack")) {
			need(n, 4, "pack");
			if (s_pack_count == FONTS_PACKS + 1) {
				fprintf(stderr, "fonts_tool: too many packs\n");
				return 2;
			}
			s_packs[s_pack_count++] =
				(struct fonts_pack){ copy(field[1]), slurp(field[2], field[3]) };
		} else if (!strcmp(field[0], "all")) {
			need(n, 2, "all");
			if (!c)
				c = build();
			for (size_t i = 0; i < fonts_style_count(c); i++)
				request(c,
					&(struct fonts_request){ .lang = field[1],
								 .style = fonts_style_name(c, i),
								 .path = "-" },
					fonts_style_name(c, i));
		} else if (!strcmp(field[0], "resolve")) {
			char where[512];

			need(n, 8, "resolve");
			if (!c)
				c = build();
			snprintf(where, sizeof(where), "%s:%s", field[6], field[7]);
			request(c,
				&(struct fonts_request){ .lang = field[1],
							 .family = field[2],
							 .weight = (uint16_t)atoi(field[3]),
							 .size = (uint16_t)atoi(field[4]),
							 .tnum = atoi(field[5]) != 0,
							 .path = field[6],
							 .line = (uint32_t)atoi(field[7]) },
				where);
		} else if (field[0][0]) {
			fprintf(stderr, "fonts_tool: unknown instruction %s\n", field[0]);
			return 2;
		}
	}
	fclose(f);
	if (!c)
		c = build();
	fonts_catalog_destroy(c);
	for (size_t i = 0; i < s_owned_count; i++)
		free(s_owned[i]);
	return 0;
}
