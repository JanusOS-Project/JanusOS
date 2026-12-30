// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The boot state's word (boot/state.h), its bits read and written past the calls: what each call
 * changes of it, and that it keeps the rest; and a word a JBM from before the stay bit wrote.
 */
#include "harness.h"

#include "boot/record.h"
#include "boot/state.h"

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/retained_mem.h>

#include <stdint.h>

#define STATE DT_NODELABEL(boot_state)
/* As state.h has it: fails 2 of slot B, the menu asked for, from0 1 */
#define WORD  (0x4a530000u | 1u << 12 | (uint32_t)BOOT_TARGET_JANUS_B << 9 | 1u << 8 | 2u)
#define STAY  (1u << 15)
#define FROM0 (7u << 12)

static const struct device *const s_mem = DEVICE_DT_GET(DT_PARENT(STATE));

static uint32_t word(void)
{
	uint32_t w = 0;

	CHECK_EQ(retained_mem_read(s_mem, DT_REG_ADDR(STATE), (uint8_t *)&w, sizeof(w)), 0);
	return w;
}

static void put(uint32_t w)
{
	CHECK_EQ(retained_mem_write(s_mem, DT_REG_ADDR(STATE), (const uint8_t *)&w, sizeof(w)), 0);
}

static void nobodys(void)
{
	struct boot_state st = { .stay = true };

	/* All its bits set, but not the magic: a register nobody wrote */
	put(0xffffffffu);
	CHECK_EQ(boot_state_get(&st), 0);
	CHECK_EQ(st.stay, false);
	CHECK_EQ(st.from0, 0);
	CHECK_EQ(st.trying, BOOT_TARGET_NONE);
	CHECK_EQ(boot_state_count_start(), 1);
	CHECK_EQ(word() & (STAY | FROM0), 1u << 12);
}

/* Each change of another field, stay set and not */
static void kept(void)
{
	for (int stay = 0; stay <= 1; stay++) {
		const uint32_t w = WORD | (stay ? STAY : 0);
		struct boot_state st;

		put(w);
		CHECK_EQ(boot_state_get(&st), 0);
		CHECK_EQ(st.stay, stay);
		CHECK_EQ(st.from0, 1);
		CHECK_EQ(st.fails, 2);
		CHECK_EQ(st.trying, BOOT_TARGET_JANUS_B);
		CHECK_EQ(st.recovery, true);
		CHECK_EQ(boot_state_set(&st), 0);
		CHECK_EQ(word(), w);
		/* JBM's count of its starts, as far as it goes, and set */
		for (int n = 2; n <= 9; n++)
			CHECK_EQ(boot_state_count_start(), n < 7 ? n : 7);
		CHECK_EQ(word(), w | FROM0);
		CHECK_EQ(boot_state_set_from0(3), 0);
		CHECK_EQ(word(), (w & ~FROM0) | 3u << 12);
		CHECK_EQ(boot_state_set_from0(0), 0);
		CHECK_EQ(word(), w & ~FROM0);
		/* JanusOS up */
		put(w);
		CHECK_EQ(boot_state_up(), 2);
		CHECK_EQ(word(), w & ~0xffu);
	}
}

static void cleared(void)
{
	for (int was = 0; was <= 1; was++) {
		put(WORD | (was ? STAY : 0));
		CHECK_EQ(boot_state_clear_from0(true), 0);
		CHECK_EQ(word(), (WORD & ~FROM0) | STAY);
		put(WORD | (was ? STAY : 0));
		CHECK_EQ(boot_state_clear_from0(false), 0);
		CHECK_EQ(word(), WORD & ~FROM0);
	}
}

void test_state(void)
{
	run("state: a word nobody wrote", nobodys);
	run("state: the rest kept", kept);
	run("state: the count cleared", cleared);
}
