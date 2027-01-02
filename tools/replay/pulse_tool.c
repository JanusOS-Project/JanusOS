// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Recorded seconds of light and movement packed on the host by the watch's own file
 * (services/health/pulse_row.c), for the tests of what reads them
 * (tools/webota/src/pulse-record.js): so they check the format, not a second idea of it.
 *
 *   pulse_tool < INPUT > ROWS
 *
 * INPUT has a line of numbers for each second: when it began, whether there was skin, the samples
 * that were missing, the counts without light and with the second lamp, the 25 readings, and x, y
 * and z of each of the 50 samples. ROWS has the bytes of each in hex.
 */
#include "health/pulse_row.h"

#include <stdio.h>
#include <stdlib.h>

static long number(void)
{
	long n;

	if (scanf("%ld", &n) != 1) {
		fprintf(stderr, "pulse_tool: a second cut off\n");
		exit(1);
	}
	return n;
}

int main(void)
{
	static struct pulse_row row;
	uint8_t out[PULSE_ROW_MAX];
	long at;

	while (scanf("%ld", &at) == 1) {
		row.s.at_ms = (uint32_t)at;
		row.s.skin = number() != 0;
		row.held = (uint16_t)number();
		row.dark = (uint16_t)number();
		row.lamp = (uint16_t)number();
		for (unsigned i = 0; i < PULSE_HZ; i++)
			row.s.pulse.light[i] = (uint16_t)number();
		for (unsigned i = 0; i < PULSE_MOTION_HZ; i++) {
			row.s.pulse.motion[i].x = (int16_t)number();
			row.s.pulse.motion[i].y = (int16_t)number();
			row.s.pulse.motion[i].z = (int16_t)number();
		}
		for (unsigned i = 0, n = pulse_row_pack(&row, out); i < n; i++)
			printf("%02x", out[i]);
		printf("\n");
	}
	return 0;
}
