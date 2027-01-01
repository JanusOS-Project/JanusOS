/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief Field tables: the layout of state and event payloads, reachable by name.
 *
 * Every state and event topic describes its payload struct with an array of struct dc_field,
 * built with DC_FIELD(). Scripts, debug tools and UI bindings use it to read and write a field
 * by name without knowing the struct.
 *
 * Integers are stored in the host's byte order. Strings are fixed size char arrays, always
 * terminated when written through this API. There are no floating point fields: store scaled
 * integers instead, e.g. tenths of a degree.
 */
#ifndef DATACENTER_FIELDS_H
#define DATACENTER_FIELDS_H

#include "datacenter/datacenter.h"

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Type of a field. */
enum dc_type {
	DC_BOOL, /**< uint8_t holding 0 or 1. */
	DC_U8, /**< uint8_t. */
	DC_S8, /**< int8_t. */
	DC_U16, /**< uint16_t. */
	DC_S16, /**< int16_t. */
	DC_U32, /**< uint32_t. */
	DC_S32, /**< int32_t. */
	DC_STR, /**< char array, terminated. */
	/** uint16_t array: a series, shown as a whole. It is neither read nor set as a number. */
	DC_U16S,
};

/** One field of a payload struct. */
struct dc_field {
	/** Field name, unique within the topic. */
	const char *name;
	/** Field type. */
	enum dc_type type;
	/** Offset in the payload. */
	uint16_t offset;
	/** Size in bytes; for #DC_STR and #DC_U16S, the size of the array. */
	uint16_t size;
};

/**
 * @brief Describe a member of a payload struct.
 *
 * @param struct_ The payload struct.
 * @param member_ The member, which also names the field.
 * @param type_   Its enum dc_type.
 */
#define DC_FIELD(struct_, member_, type_)                 \
	{ .name = #member_,                               \
	  .type = (type_),                                \
	  .offset = (uint16_t)offsetof(struct_, member_), \
	  .size = (uint16_t)sizeof(((struct_ *)0)->member_) }

/**
 * @brief Find a field of a state or event topic.
 *
 * @param t    The topic.
 * @param name Field name.
 * @return The field, or NULL if the topic has no such field.
 */
const struct dc_field *dc_field_find(const struct dc_topic *t, const char *name);

/**
 * @brief Read an integer or boolean field.
 *
 * @param f     The field.
 * @param data  A payload.
 * @param value Receives the value.
 * @retval DC_OK     Done.
 * @retval DC_EINVAL An argument is NULL, or @p f is a string or a series.
 */
int dc_field_get_int(const struct dc_field *f, const void *data, int64_t *value);

/**
 * @brief Write an integer or boolean field.
 *
 * @param f     The field.
 * @param data  A payload.
 * @param value The value; a boolean takes only 0 or 1.
 * @retval DC_OK     Done.
 * @retval DC_EINVAL An argument is NULL, @p f is a string or a series, or @p value does not fit.
 */
int dc_field_set_int(const struct dc_field *f, void *data, int64_t value);

/**
 * @brief Write a string field, cutting it short if it does not fit.
 *
 * @param f    The field.
 * @param data A payload.
 * @param s    The string.
 * @retval DC_OK     Done.
 * @retval DC_EINVAL An argument is NULL, or @p f is not a string.
 */
int dc_field_set_str(const struct dc_field *f, void *data, const char *s);

/**
 * @brief Format a field as text: decimal integers, 0 or 1 for booleans, strings as they are, a
 *        series with a comma between its values.
 *
 * @param f    The field.
 * @param data A payload.
 * @param buf  Receives the text, always terminated when @p size is not 0.
 * @param size Size of @p buf.
 * @retval DC_OK     Done.
 * @retval DC_EINVAL An argument is NULL.
 * @retval DC_ENOMEM The text was cut short.
 */
int dc_field_format(const struct dc_field *f, const void *data, char *buf, size_t size);

/**
 * @brief Set a field from text, in the format dc_field_format() writes.
 *
 * Booleans also accept "true" and "false". A series cannot be set.
 *
 * @param f    The field.
 * @param data A payload.
 * @param text The text.
 * @retval DC_OK     Done.
 * @retval DC_EINVAL An argument is NULL, @p f is a series, the text is not a number, or the number
 *                   does not fit.
 */
int dc_field_parse(const struct dc_field *f, void *data, const char *text);

#ifdef __cplusplus
}
#endif

#endif /* DATACENTER_FIELDS_H */
