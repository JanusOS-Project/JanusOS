// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The reader of a Repeat's source on the host, for tools/repeat_source.py, which builds it with
 * the host's C compiler: the firmware's own reader, so that the image build and the checks take
 * and reject the sources the firmware does, within its limits, and see the texts it makes.
 *
 *   repeat_tool SOURCE TEXT
 *
 * It prints for each item its line in SOURCE, a tab, TEXT as the reader expands it for that item
 * and a NUL, which no source and no page has; or, when the reader rejects SOURCE, the line it
 * stopped at, a tab and why.
 *
 * Exits 0 when the reader takes both, 1 when it rejects SOURCE, 2 when SOURCE cannot be read and
 * 3 when TEXT refers to a field SOURCE does not have.
 */

/* read_source() and substitute() are gui/loader/source/repeat.c's own, which this compiles as the
 * firmware does, included rather than linked: they are static, and the reader's interface stays
 * what the firmware needs. */
#include "loader/source/repeat.c"

#include <stdio.h>
#include <stdlib.h>

/* What ui_expand() calls of the rest of the page reader, which needs Expat, the font catalog and
 * the resource paths. The tool reads sources and never expands a page: none of them is called. */
const char *ui_text(const struct ui_node *node, enum ui_key key)
{
	(void)node;
	(void)key;
	abort();
}

enum ui_error ui_validate(const struct ui_document *doc, struct ui_node *node)
{
	(void)doc;
	(void)node;
	abort();
}

enum ui_error ui_crown_targets(const struct ui_document *doc, uint32_t *line)
{
	(void)doc;
	(void)line;
	abort();
}

/* The reader's diagnostic for error, as ui_message() words it, with the limits of a source */
static void report(enum ui_error error, unsigned int line)
{
	printf("%u\t", line);
	if (error == UI_LIMIT)
		printf("page limit exceeded: a source has at most %u items and %u bytes\n",
		       UI_REPEAT_ITEMS, UI_REPEAT_BYTES);
	else if (error == UI_REPEAT_SOURCE)
		printf("invalid Repeat source\n");
	else
		printf("page reader error %d\n", (int)error);
}

/* The line of bytes that at is on, from 1 */
static unsigned int line_of(const char *bytes, const char *at)
{
	unsigned int line = 1;

	for (; bytes < at; bytes++)
		line += *bytes == '\n';
	return line;
}

int main(int argc, char **argv)
{
	const char *fault, *p, *e, *next;
	enum ui_error error;
	unsigned int line = 2;
	struct source s;
	char *bytes, *text;
	long len = -1;
	FILE *f;

	if (argc != 3) {
		fprintf(stderr, "usage: repeat_tool SOURCE TEXT\n");
		return 2;
	}
	f = fopen(argv[1], "rb");
	if (f && !fseek(f, 0, SEEK_END))
		len = ftell(f);
	bytes = len >= 0 ? malloc((size_t)len + 1) : NULL;
	if (!bytes || fseek(f, 0, SEEK_SET) || fread(bytes, 1, (size_t)len, f) != (size_t)len) {
		fprintf(stderr, "repeat_tool: cannot read %s\n", argv[1]);
		return 2;
	}
	fclose(f);
	error = read_source(bytes, (size_t)len, &s, &fault);
	if (error) {
		report(error, line_of(bytes, fault));
		free(bytes);
		return 1;
	}
	if (substitute(&s, argv[2], NULL, NULL, NULL) < 0)
		return 3;
	for (p = s.items; p < s.end; p = next, line++) {
		e = line_end(p, s.end, &next);
		len = substitute(&s, argv[2], p, e, NULL);
		text = malloc((size_t)len + 1);
		if (!text)
			return 2;
		substitute(&s, argv[2], p, e, text);
		printf("%u\t%.*s%c", line, (int)len, text, '\0');
		free(text);
	}
	free(bytes);
	return fflush(stdout) || ferror(stdout) ? 2 : 0;
}
