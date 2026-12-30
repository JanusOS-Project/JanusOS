// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Where a program goes in the watch's PSRAM (boot/place.h), for programs made up here, their
 * vector tables only: JanusOS at the top, ending where the PSRAM does, a JBM at the
 * bottom; one not linked to run there, as JanusOS linked at the bottom, which would run over
 * JBM, refused, and one larger than its room.
 */
#include "harness.h"

#include "boot/place.h"

#include <errno.h>
#include <string.h>

#define AT   0x10000000U
#define SIZE (8U << 20)
#define INST (2U << 20)
#define CODE 0x3c0000U

static const struct boot_psram s_psram = { AT, SIZE, INST, CODE };
static uint32_t s_image[2];

/* A program whose reset handler is at reset */
static const void *image(uint32_t reset)
{
	s_image[0] = 0x60000400U;
	s_image[1] = reset | 1U;
	return s_image;
}

static void janus_top(void)
{
	uint32_t at = 0;

	/* 768 KB, linked at the top: its reset handler a little way in */
	CHECK_EQ(boot_place(&s_psram, image(AT + SIZE - 0xc0000 + 0x50d0), 0xc0000, false, &at), 0);
	CHECK_EQ(at, AT + SIZE - 0xc0000);
	/* A code slot's whole room */
	CHECK_EQ(boot_place(&s_psram, image(AT + SIZE - CODE + 0x100), CODE, false, &at), 0);
	CHECK_EQ(at, AT + SIZE - CODE);
}

static void janus_at_bottom(void)
{
	uint32_t at = 0;

	/* Linked where JBM runs, as every JanusOS before this layout */
	CHECK_EQ(boot_place(&s_psram, image(AT + 0x50d0), 0xc0000, false, &at), -ENOEXEC);
	CHECK_EQ(at, AT + SIZE - 0xc0000);
	/* Linked at the top, but for a length other than its own: it would not end at the top */
	CHECK_EQ(boot_place(&s_psram, image(AT + SIZE - 0xc0000 + 0x50d0), 0x20000, false, &at),
		 -ENOEXEC);
	/* Bytes after its room, its reset handler still in the image as placed: not its room */
	CHECK_EQ(boot_place(&s_psram, image(AT + SIZE - 0xc0000 + 0x50d0), 0xc0000 + 0x100, false,
			    &at),
		 -ENOEXEC);
}

static void janus_too_big(void)
{
	uint32_t at;

	CHECK_EQ(boot_place(&s_psram, image(AT + SIZE - CODE - 0x10000 + 0x100), CODE + 0x10000,
			    false, &at),
		 -EINVAL);
	CHECK_EQ(boot_place(&s_psram, image(AT + SIZE - 4), 4, false, &at), -EINVAL);
}

static void jbm(void)
{
	uint32_t at = 0;

	CHECK_EQ(boot_place(&s_psram, image(AT + 0x8e64), 0xa8434, true, &at), 0);
	CHECK_EQ(at, AT);
	/* Linked at the top, as JanusOS is: refused as a JBM */
	CHECK_EQ(boot_place(&s_psram, image(AT + SIZE - 0xa8434 + 0x100), 0xa8434, true, &at),
		 -ENOEXEC);
	CHECK_EQ(boot_place(&s_psram, image(AT + 0x100), INST + 4, true, &at), -EINVAL);
}

void test_place(void)
{
	run("place: JanusOS at the top", janus_top);
	run("place: JanusOS linked elsewhere refused", janus_at_bottom);
	run("place: JanusOS too big", janus_too_big);
	run("place: JBM at the bottom", jbm);
}
