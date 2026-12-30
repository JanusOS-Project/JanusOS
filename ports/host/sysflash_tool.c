// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 *   janus_sysflash [--broken] FLASH FLASH_SIZE IMG SYS_OFFSET SYS_SIZE
 *
 * sysflash_prepare() as a program of its own, for the build: on mps2 twister runs QEMU without
 * the bridge, so the build puts the /sys image into the flash file QEMU reads
 * (cmake/janus_sys.cmake).
 */
#include "sysflash.h"

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* A size given in bytes; false if s is not one */
static bool size_arg(const char *s, size_t *v)
{
	char *end;
	unsigned long long n = strtoull(s, &end, 0);

	if (*s == '\0' || *end != '\0')
		return false;
	*v = (size_t)n;
	return true;
}

int main(int argc, char **argv)
{
	bool broken = argc > 1 && !strcmp(argv[1], "--broken");
	char **a = argv + 1 + broken;
	size_t flash_size, off, sys_size;

	if (argc - 1 - broken != 5 || !size_arg(a[1], &flash_size) || !size_arg(a[3], &off) ||
	    !size_arg(a[4], &sys_size)) {
		fprintf(stderr, "usage: %s [--broken] FLASH FLASH_SIZE IMG SYS_OFFSET SYS_SIZE\n",
			argv[0]);
		return 2;
	}
	return sysflash_prepare(a[0], flash_size, a[2], off, sys_size, broken) ? 1 : 0;
}
