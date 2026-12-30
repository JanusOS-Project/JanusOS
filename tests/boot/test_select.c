// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * What to start (boot/select.h), from records and boot states made up here: the latest image
 * first, on trial if not confirmed; one that failed its trials given up for the other; a
 * confirmed one failing, the menu; the menu when asked, and with nothing to start.
 */
#include "harness.h"

#include "boot/select.h"

#include <string.h>

#define LIMIT 3

static struct boot_rec_state s_rec;

static void none(void)
{
	memset(&s_rec, 0, sizeof(s_rec));
	for (int t = 0; t < BOOT_TARGET_COUNT; t++)
		s_rec.slot[t].sys_target = BOOT_TARGET_NONE;
}

/* An image in slot t, of PREPARED seq */
static void image(uint8_t t, uint32_t seq, bool confirmed, bool abandoned)
{
	s_rec.slot[t].image_seq = seq;
	s_rec.slot[t].image_ok = true;
	s_rec.slot[t].confirmed = confirmed;
	s_rec.slot[t].abandoned = abandoned;
}

static struct boot_pick pick(uint8_t fails, uint8_t trying, bool recovery)
{
	struct boot_state bs = { .fails = fails, .trying = trying, .recovery = recovery };
	struct boot_pick p;

	boot_select(&s_rec, &bs, LIMIT, &p);
	return p;
}

static void nothing(void)
{
	struct boot_pick p;

	none();
	p = pick(0, 0xff, false);
	CHECK_EQ(p.start, BOOT_TARGET_NONE);
	CHECK_EQ(p.why, BOOT_MENU_NONE);
	/* An image under way, PREPARED and not in: not one to start */
	s_rec.slot[BOOT_TARGET_JANUS_A].image_seq = 4;
	p = pick(0, 0xff, false);
	CHECK_EQ(p.why, BOOT_MENU_NONE);
	/* JBM's own slots are not JanusOS */
	image(BOOT_TARGET_JBM_A, 2, true, false);
	p = pick(0, 0xff, false);
	CHECK_EQ(p.why, BOOT_MENU_NONE);
}

static void latest(void)
{
	struct boot_pick p;

	none();
	image(BOOT_TARGET_JANUS_A, 2, true, false);
	p = pick(0, 0xff, false);
	CHECK_EQ(p.start, BOOT_TARGET_JANUS_A);
	CHECK_EQ(p.trial, false);
	CHECK_EQ(p.abandon, BOOT_TARGET_NONE);
	/* A newer one in B, not confirmed: it, on trial */
	image(BOOT_TARGET_JANUS_B, 9, false, false);
	p = pick(0, 0xff, false);
	CHECK_EQ(p.start, BOOT_TARGET_JANUS_B);
	CHECK_EQ(p.trial, true);
	/* Failing, but not yet as often as it may */
	p = pick(LIMIT - 1, BOOT_TARGET_JANUS_B, false);
	CHECK_EQ(p.start, BOOT_TARGET_JANUS_B);
	/* The failures of A are not B's */
	p = pick(LIMIT, BOOT_TARGET_JANUS_A, false);
	CHECK_EQ(p.start, BOOT_TARGET_JANUS_B);
	CHECK_EQ(p.abandon, BOOT_TARGET_NONE);
}

static void fall_back(void)
{
	struct boot_pick p;

	none();
	image(BOOT_TARGET_JANUS_A, 2, true, false);
	image(BOOT_TARGET_JANUS_B, 9, false, false);
	/* B failed its trials: given up, A started, confirmed */
	p = pick(LIMIT, BOOT_TARGET_JANUS_B, false);
	CHECK_EQ(p.abandon, BOOT_TARGET_JANUS_B);
	CHECK_EQ(p.start, BOOT_TARGET_JANUS_A);
	CHECK_EQ(p.trial, false);
	/* Once B is given up, A, whatever B's failures */
	s_rec.slot[BOOT_TARGET_JANUS_B].abandoned = true;
	p = pick(LIMIT, BOOT_TARGET_JANUS_B, false);
	CHECK_EQ(p.start, BOOT_TARGET_JANUS_A);
	CHECK_EQ(p.abandon, BOOT_TARGET_NONE);
	/* Both on trial, both failing: B given up, A tried in its turn */
	image(BOOT_TARGET_JANUS_A, 2, false, false);
	image(BOOT_TARGET_JANUS_B, 9, false, false);
	p = pick(LIMIT, BOOT_TARGET_JANUS_B, false);
	CHECK_EQ(p.abandon, BOOT_TARGET_JANUS_B);
	CHECK_EQ(p.start, BOOT_TARGET_JANUS_A);
	CHECK_EQ(p.trial, true);
	s_rec.slot[BOOT_TARGET_JANUS_B].abandoned = true;
	p = pick(LIMIT, BOOT_TARGET_JANUS_A, false);
	CHECK_EQ(p.abandon, BOOT_TARGET_JANUS_A);
	CHECK_EQ(p.start, BOOT_TARGET_NONE);
	CHECK_EQ(p.why, BOOT_MENU_NONE);
}

static void failing_confirmed(void)
{
	struct boot_pick p;

	none();
	image(BOOT_TARGET_JANUS_A, 2, false, false);
	image(BOOT_TARGET_JANUS_B, 9, true, false);
	/* A confirmed JanusOS failing is not given up: the menu, the other not tried behind it */
	p = pick(LIMIT, BOOT_TARGET_JANUS_B, false);
	CHECK_EQ(p.start, BOOT_TARGET_NONE);
	CHECK_EQ(p.why, BOOT_MENU_FAILING);
	CHECK_EQ(p.abandon, BOOT_TARGET_NONE);
}

/* /sys, one partition: a slot whose /sys a later install overwrote is not started */
static void sys_shared(void)
{
	struct boot_pick p;

	none();
	image(BOOT_TARGET_JANUS_A, 2, true, false);
	image(BOOT_TARGET_JANUS_B, 9, false, false);
	s_rec.slot[BOOT_TARGET_JANUS_A].sys.len = 100;
	s_rec.slot[BOOT_TARGET_JANUS_B].sys.len = 200;
	/* B failed: given up, but A's /sys is gone with B's install, so nothing to start */
	p = pick(LIMIT, BOOT_TARGET_JANUS_B, false);
	CHECK_EQ(p.abandon, BOOT_TARGET_JANUS_B);
	CHECK_EQ(p.start, BOOT_TARGET_NONE);
	CHECK_EQ(p.why, BOOT_MENU_NONE);
	/* B came with the same image of /sys as A's, as JanusOS's own update records: A started */
	s_rec.slot[BOOT_TARGET_JANUS_A].sys.crc = 0x1234;
	s_rec.slot[BOOT_TARGET_JANUS_B].sys.len = 100;
	s_rec.slot[BOOT_TARGET_JANUS_B].sys.crc = 0x1234;
	p = pick(LIMIT, BOOT_TARGET_JANUS_B, false);
	CHECK_EQ(p.start, BOOT_TARGET_JANUS_A);
	/* Of the same length, another image: not started */
	s_rec.slot[BOOT_TARGET_JANUS_B].sys.crc = 0x1235;
	p = pick(LIMIT, BOOT_TARGET_JANUS_B, false);
	CHECK_EQ(p.start, BOOT_TARGET_NONE);
	/* B came without a /sys of its own: A's is still there, A is started */
	s_rec.slot[BOOT_TARGET_JANUS_B].sys.len = 0;
	p = pick(LIMIT, BOOT_TARGET_JANUS_B, false);
	CHECK_EQ(p.start, BOOT_TARGET_JANUS_A);
	/* Neither brought one: either goes */
	s_rec.slot[BOOT_TARGET_JANUS_A].sys.len = 0;
	p = pick(0, 0xff, false);
	CHECK_EQ(p.start, BOOT_TARGET_JANUS_B);
}

static void asked(void)
{
	struct boot_pick p;

	none();
	image(BOOT_TARGET_JANUS_A, 2, true, false);
	p = pick(0, 0xff, true);
	CHECK_EQ(p.start, BOOT_TARGET_NONE);
	CHECK_EQ(p.why, BOOT_MENU_ASKED);
}

void test_select(void)
{
	run("select: nothing to start", nothing);
	run("select: the latest image", latest);
	run("select: falling back", fall_back);
	run("select: a confirmed one failing", failing_confirmed);
	run("select: /sys shared", sys_shared);
	run("select: the menu asked for", asked);
}
