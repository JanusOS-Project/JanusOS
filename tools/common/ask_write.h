/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * For a program that writes the NAND only when the host says so (ask_write.c).
 */
#ifndef JANUS_TESTS_ASK_WRITE_H_
#define JANUS_TESTS_ASK_WRITE_H_

#include <stdbool.h>

/*
 * Whether to write: "WHO: write? send "write" to write, anything else stops" said on the
 * console, then a line read from it; true only if the line is "write".
 */
bool ask_write(const char *who);

#endif /* JANUS_TESTS_ASK_WRITE_H_ */
