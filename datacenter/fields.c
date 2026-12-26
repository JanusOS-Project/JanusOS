// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Field tables: reading and writing payload fields by name and as text.
 */
#include "datacenter/fields.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Any integer field, copied in and out with memcpy since payload fields may be unaligned */
union dc_int {
	uint8_t u8;
	int8_t s8;
	uint16_t u16;
	int16_t s16;
	uint32_t u32;
	int32_t s32;
};

const struct dc_field *dc_field_find(const struct dc_topic *t, const char *name)
{
	if (t == NULL || name == NULL)
		return NULL;

	for (size_t i = 0; i < t->nfields; i++) {
		if (strcmp(t->fields[i].name, name) == 0)
			return &t->fields[i];
	}
	return NULL;
}

int dc_field_get_int(const struct dc_field *f, const void *data, int64_t *value)
{
	union dc_int v;

	if (f == NULL || data == NULL || value == NULL || f->type == DC_STR || f->type == DC_U16S)
		return DC_EINVAL;

	memcpy(&v, (const uint8_t *)data + f->offset, f->size);
	switch (f->type) {
	case DC_BOOL:
	case DC_U8:
		*value = v.u8;
		break;
	case DC_S8:
		*value = v.s8;
		break;
	case DC_U16:
		*value = v.u16;
		break;
	case DC_S16:
		*value = v.s16;
		break;
	case DC_U32:
		*value = v.u32;
		break;
	case DC_S32:
		*value = v.s32;
		break;
	case DC_STR:
	case DC_U16S:
		/* Ruled out above; listed so that -Wswitch sees every type */
		return DC_EINVAL;
	}
	return DC_OK;
}

int dc_field_set_int(const struct dc_field *f, void *data, int64_t value)
{
	union dc_int v;

	if (f == NULL || data == NULL)
		return DC_EINVAL;

	switch (f->type) {
	case DC_BOOL:
		if (value < 0 || value > 1)
			return DC_EINVAL;
		v.u8 = (uint8_t)value;
		break;
	case DC_U8:
		if (value < 0 || value > UINT8_MAX)
			return DC_EINVAL;
		v.u8 = (uint8_t)value;
		break;
	case DC_S8:
		if (value < INT8_MIN || value > INT8_MAX)
			return DC_EINVAL;
		v.s8 = (int8_t)value;
		break;
	case DC_U16:
		if (value < 0 || value > UINT16_MAX)
			return DC_EINVAL;
		v.u16 = (uint16_t)value;
		break;
	case DC_S16:
		if (value < INT16_MIN || value > INT16_MAX)
			return DC_EINVAL;
		v.s16 = (int16_t)value;
		break;
	case DC_U32:
		if (value < 0 || value > UINT32_MAX)
			return DC_EINVAL;
		v.u32 = (uint32_t)value;
		break;
	case DC_S32:
		if (value < INT32_MIN || value > INT32_MAX)
			return DC_EINVAL;
		v.s32 = (int32_t)value;
		break;
	case DC_STR:
	case DC_U16S:
		return DC_EINVAL;
	}
	memcpy((uint8_t *)data + f->offset, &v, f->size);
	return DC_OK;
}

int dc_field_set_str(const struct dc_field *f, void *data, const char *s)
{
	char *dst;
	size_t len;

	if (f == NULL || data == NULL || s == NULL || f->type != DC_STR)
		return DC_EINVAL;

	dst = (char *)data + f->offset;
	len = strlen(s);
	if (len > (size_t)f->size - 1)
		len = (size_t)f->size - 1;
	memcpy(dst, s, len);
	/* Clear the rest too, so equal strings make equal payloads */
	memset(dst + len, 0, f->size - len);
	return DC_OK;
}

/* The values with a comma between; the length it would have, as snprintf() */
static int format_series(const struct dc_field *f, const void *data, char *buf, size_t size)
{
	const uint8_t *at = (const uint8_t *)data + f->offset;
	size_t used = 0;
	uint16_t v;

	for (size_t i = 0; i < f->size / sizeof(v); i++) {
		int n;

		memcpy(&v, at + i * sizeof(v), sizeof(v));
		n = snprintf(used < size ? buf + used : NULL, used < size ? size - used : 0,
			     i == 0 ? "%u" : ",%u", (unsigned int)v);
		if (n < 0)
			return n;
		used += (size_t)n;
	}
	return (int)used;
}

int dc_field_format(const struct dc_field *f, const void *data, char *buf, size_t size)
{
	int64_t v;
	int n;

	if (f == NULL || data == NULL || buf == NULL)
		return DC_EINVAL;
	if (size == 0)
		return DC_ENOMEM;

	if (f->type == DC_STR) {
		const char *s = (const char *)data + f->offset;
		/* Not strnlen(), which C11 lacks: a full field has no terminator */
		const char *nul = memchr(s, '\0', f->size);
		int len = nul != NULL ? (int)(nul - s) : (int)f->size;

		n = snprintf(buf, size, "%.*s", len, s);
	} else if (f->type == DC_U16S) {
		n = format_series(f, data, buf, size);
	} else {
		dc_field_get_int(f, data, &v);
		n = snprintf(buf, size, "%lld", (long long)v);
	}
	return n < 0 || (size_t)n >= size ? DC_ENOMEM : DC_OK;
}

int dc_field_parse(const struct dc_field *f, void *data, const char *text)
{
	long long v;
	char *end;

	if (f == NULL || data == NULL || text == NULL)
		return DC_EINVAL;

	if (f->type == DC_STR)
		return dc_field_set_str(f, data, text);
	if (f->type == DC_BOOL && strcmp(text, "true") == 0)
		return dc_field_set_int(f, data, 1);
	if (f->type == DC_BOOL && strcmp(text, "false") == 0)
		return dc_field_set_int(f, data, 0);

	v = strtoll(text, &end, 10);
	if (end == text || *end != '\0')
		return DC_EINVAL;
	return dc_field_set_int(f, data, v);
}
