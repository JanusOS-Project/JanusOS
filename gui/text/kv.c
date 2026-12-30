// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Our own text file format, used by language packs and face.txt.
 */
#include "text/text.h"

#include <string.h>

static char *trim(char *s)
{
	char *end;

	while (*s == ' ' || *s == '\t' || *s == '\r')
		s++;
	end = s + strlen(s);
	while (end > s && (end[-1] == ' ' || end[-1] == '\t' || end[-1] == '\r'))
		end--;
	*end = '\0';
	return s;
}

/* Turn the escapes of a value into the characters they stand for, in place */
static void unescape(char *s)
{
	char *out = s;

	while (*s) {
		if (s[0] == '\\' && s[1]) {
			s++;
			*out++ = *s == 'n' ? '\n' : (*s == 't' ? '\t' : *s);
			s++;
			continue;
		}
		*out++ = *s++;
	}
	*out = '\0';
}

int kv_parse(char *text, const struct kv_handler *h, void *user)
{
	char empty[] = "";
	char *section = empty;
	int errors = 0;
	int line = 0;

	while (text && *text) {
		char *nl = strchr(text, '\n');
		char *l, *eq;

		if (nl)
			*nl = '\0';
		line++;
		l = trim(text);
		text = nl ? nl + 1 : NULL;

		if (*l == '\0' || *l == '#')
			continue;
		if (*l == '[') {
			char *close = strchr(l, ']');

			if (close == NULL || close[1] != '\0') {
				errors++;
				if (h->error)
					h->error(user, line, l);
				continue;
			}
			*close = '\0';
			section = trim(l + 1);
			continue;
		}
		eq = strchr(l, '=');
		if (eq == NULL || eq == l) {
			errors++;
			if (h->error)
				h->error(user, line, l);
			continue;
		}
		*eq = '\0';
		l = trim(l);
		eq = trim(eq + 1);
		unescape(eq);
		if (h->pair)
			h->pair(user, section, l, eq, line);
	}
	return errors;
}

static unsigned int s_file_reads;

unsigned int text_file_reads(void)
{
	return s_file_reads;
}

char *text_read_file(const char *path, size_t *size)
{
	uint32_t len = 0, got = 0;
	char *buf = NULL;
	lv_fs_file_t f;

	s_file_reads++;
	if (lv_fs_open(&f, path, LV_FS_MODE_RD) != LV_FS_RES_OK)
		return NULL;
	if (lv_fs_seek(&f, 0, LV_FS_SEEK_END) != LV_FS_RES_OK ||
	    lv_fs_tell(&f, &len) != LV_FS_RES_OK ||
	    lv_fs_seek(&f, 0, LV_FS_SEEK_SET) != LV_FS_RES_OK)
		goto out;
	buf = lv_malloc(len + 1);
	if (buf == NULL)
		goto out;
	if (lv_fs_read(&f, buf, len, &got) != LV_FS_RES_OK || got != len) {
		lv_free(buf);
		buf = NULL;
		goto out;
	}
	buf[len] = '\0';
	if (size)
		*size = len;
out:
	lv_fs_close(&f);
	return buf;
}
