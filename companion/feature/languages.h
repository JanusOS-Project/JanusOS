/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The languages the watch has, from the list the language page shows too, lang/index.txt: what the
 * settings feature needs of the file system (feature/zephyr/languages.c).
 */
#ifndef COMPANION_FEATURE_LANGUAGES_H
#define COMPANION_FEATURE_LANGUAGES_H

#include "companion/feature/settings.h"

/*
 * Read the list, of the user's resources if they have one, else the system's. What does not fit a
 * struct feature_language or is past max is left out. Returns how many are in out, 0 without a
 * list.
 */
unsigned int languages_read(struct feature_language *out, unsigned int max);

#endif /* COMPANION_FEATURE_LANGUAGES_H */
