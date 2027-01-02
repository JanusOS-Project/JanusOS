// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The pulse module on the host, for judge.py, which builds this together with
 * services/health/pulse.c or with another module behind health/pulse.h: seconds from the standard
 * input, struct pulse_second as the watch has it, each after a byte that is 1 to begin anew, and
 * a rate for each to the standard output, struct pulse_rate.
 */
#include "health/pulse.h"

#include <stdio.h>

int main(void)
{
	struct pulse_second s;
	struct pulse_rate rate;
	int begin;

	while ((begin = getchar()) != EOF) {
		if (fread(&s, sizeof(s), 1, stdin) != 1) {
			fprintf(stderr, "half a second at the end\n");
			return 1;
		}
		if (begin)
			pulse_begin();
		rate = pulse_feed(&s);
		if (fwrite(&rate, sizeof(rate), 1, stdout) != 1)
			return 1;
	}
	return 0;
}
