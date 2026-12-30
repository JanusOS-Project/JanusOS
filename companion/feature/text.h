/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Text from a phone, inside companion/feature only: whether a setting may be it, and how the watch
 * can show it whatever it is.
 */
#ifndef COMPANION_FEATURE_TEXT_H
#define COMPANION_FEATURE_TEXT_H

#include <stdbool.h>
#include <stddef.h>

/*
 * Whether s, NUL-terminated within size bytes, is a name as settings/device takes it: not empty,
 * UTF-8, without control characters.
 */
bool text_is_name(const char *s, size_t size);

/*
 * s, NUL-terminated, into out, of size bytes with the NUL: a space for each control character, a
 * question mark for each byte that is not UTF-8, cut between characters where it does not fit.
 */
void text_clean(char *out, size_t size, const char *s);

#endif /* COMPANION_FEATURE_TEXT_H */
