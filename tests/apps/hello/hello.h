/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * What the two parts of the hello apps share: the value of their state topic, and where the code
 * of each starts. One code for the four of them, built once per app, each in its own memory.
 * Nothing but the C library's headers, so that the code can include it.
 */
#ifndef APPS_HELLO_HELLO_H
#define APPS_HELLO_HELLO_H

#include <stdint.h>

/* State "hello<n>/main", which the pages show as "main.count" */
struct hello_main {
	/* Taps so far */
	int32_t count;
};

/* Each app's code, in user mode: the same code, built as each of these */
void hello0_run(void *arg);
void hello1_run(void *arg);
void hello2_run(void *arg);
void hello3_run(void *arg);

#endif /* APPS_HELLO_HELLO_H */
