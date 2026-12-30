// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The list of languages from its file, which tools/gen_lang_index.py makes: a comment in the first
 * line, then a line for each language, its code, a tab and its name.
 */
#include "feature/languages.h"

#include "resources/path.h"

#include <zephyr/fs/fs.h>
#include <zephyr/sys/util.h>

#include <errno.h>
#include <stdbool.h>
#include <string.h>

/*
 * The user's resources come before the system's, as everywhere, in a build that reads them
 * (docs/architecture/resources.md)
 */
static const char *const s_paths[] = { "/user/lang/index.txt", "/sys/lang/index.txt" };

/* The line being read: one longer than this is no language */
struct line {
	char text[sizeof(struct feature_language) + 1];
	size_t len;
	bool too_long;
};

/* Whether the line is a language, and that */
static bool parse(struct line *l, struct feature_language *out)
{
	char *tab;
	size_t code, name;

	l->text[l->len] = '\0';
	if (l->too_long || l->text[0] == '#')
		return false;
	tab = memchr(l->text, '\t', l->len);
	if (tab == NULL)
		return false;
	code = (size_t)(tab - l->text);
	name = strlen(tab + 1);
	if (code == 0 || code >= sizeof(out->code) || name == 0 || name >= sizeof(out->name))
		return false;
	memset(out, 0, sizeof(*out));
	memcpy(out->code, l->text, code);
	memcpy(out->name, tab + 1, name);
	return true;
}

static unsigned int read_all(struct fs_file_t *f, struct feature_language *out, unsigned int max)
{
	struct line line = { 0 };
	unsigned int count = 0;
	char chunk[64];
	ssize_t got;

	while ((got = fs_read(f, chunk, sizeof(chunk))) > 0) {
		for (ssize_t i = 0; i < got && count < max; i++) {
			if (chunk[i] == '\n') {
				count += parse(&line, &out[count]);
				line.len = 0;
				line.too_long = false;
			} else if (line.len < sizeof(line.text) - 1) {
				line.text[line.len++] = chunk[i];
			} else {
				line.too_long = true;
			}
		}
	}
	/* The last line may lack its end */
	if (count < max && line.len > 0)
		count += parse(&line, &out[count]);
	return count;
}

unsigned int languages_read(struct feature_language *out, unsigned int max)
{
	unsigned int count = 0;

	for (size_t i = resource_overrides() ? 0 : 1; i < ARRAY_SIZE(s_paths); i++) {
		struct fs_file_t f;
		int rc;

		fs_file_t_init(&f);
		rc = fs_open(&f, s_paths[i], FS_O_READ);
		if (rc != 0)
			continue;
		count = read_all(&f, out, max);
		(void)fs_close(&f);
		break;
	}
	return count;
}
