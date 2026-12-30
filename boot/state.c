// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The boot state word in retained memory, see boot/state.h.
 */
#include "boot/state.h"

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/reboot.h>
#include <zephyr/sys/util.h>

#include <errno.h>

LOG_MODULE_REGISTER(boot, CONFIG_JANUS_BOOT_LOG_LEVEL);

#if DT_NODE_HAS_STATUS_OKAY(DT_NODELABEL(boot_state))
#include <zephyr/drivers/retained_mem.h>
#include <zephyr/retention/retention.h>

#define STATE_DEV DEVICE_DT_GET(DT_NODELABEL(boot_state))
#endif

#define RECOVERY_BIT BIT(8)
#define FAILS_MASK   0xffu
#define TRYING_SHIFT 9
#define TRYING_MASK  0x7u
#define TRYING_NONE  7u
#define FROM0_SHIFT  12
#define FROM0_MASK   0x7u
#define STAY_BIT     BIT(15)

/* A word as boot/state.h lays it out; one nobody wrote is nothing */
static void unpack(uint32_t w, struct boot_state *st)
{
	uint32_t t;

	st->fails = 0;
	st->recovery = false;
	st->trying = 0xff;
	st->from0 = 0;
	st->stay = false;
	if (w >> 16 != BOOT_STATE_MAGIC)
		return;
	st->fails = w & FAILS_MASK;
	st->recovery = (w & RECOVERY_BIT) != 0;
	t = (w >> TRYING_SHIFT) & TRYING_MASK;
	st->trying = t == TRYING_NONE ? 0xff : (uint8_t)t;
	st->from0 = (w >> FROM0_SHIFT) & FROM0_MASK;
	st->stay = (w & STAY_BIT) != 0;
}

int boot_state_get(struct boot_state *st)
{
	unpack(0, st);
#ifdef STATE_DEV
	uint32_t w;
	int rc;

	if (!device_is_ready(STATE_DEV))
		return -ENODEV;
	rc = retention_read(STATE_DEV, 0, (uint8_t *)&w, sizeof(w));
	if (rc != 0)
		return rc;
	unpack(w, st);
	return 0;
#else
	return -ENODEV;
#endif
}

#ifdef STATE_DEV
static uint32_t pack(const struct boot_state *st)
{
	uint32_t w = (uint32_t)BOOT_STATE_MAGIC << 16 | st->fails;
	uint32_t t = st->trying < TRYING_NONE ? st->trying : TRYING_NONE;

	if (st->recovery)
		w |= RECOVERY_BIT;
	w |= t << TRYING_SHIFT;
	w |= (uint32_t)MIN(st->from0, FROM0_MASK) << FROM0_SHIFT;
	if (st->stay)
		w |= STAY_BIT;
	return w;
}
#endif

int boot_state_set(const struct boot_state *st)
{
#ifdef STATE_DEV
	uint32_t w = pack(st);

	if (!device_is_ready(STATE_DEV))
		return -ENODEV;
	return retention_write(STATE_DEV, 0, (const uint8_t *)&w, sizeof(w));
#else
	(void)st;
	return -ENODEV;
#endif
}

/* from0_change()'s count for one more than it is, and its stay for as it is */
#define ONE_MORE (-1)
#define AS_IT_IS (-1)

/*
 * from0 one more, or count, and stay, in the retention area's own memory, its word at the area's
 * offset: no prefix, no checksum, so that it is there from PRE_KERNEL_1 on. from0 after, or an
 * error
 */
static int from0_change(int count, int stay)
{
#ifdef STATE_DEV
	const struct device *mem = DEVICE_DT_GET(DT_PARENT(DT_NODELABEL(boot_state)));
	const off_t off = DT_REG_ADDR(DT_NODELABEL(boot_state));
	struct boot_state st;
	uint32_t w;
	int rc;

	if (!device_is_ready(mem))
		return -ENODEV;
	rc = retained_mem_read(mem, off, (uint8_t *)&w, sizeof(w));
	if (rc != 0)
		return rc;
	unpack(w, &st);
	st.from0 = MIN(count == ONE_MORE ? st.from0 + 1U : (uint32_t)count, FROM0_MASK);
	if (stay != AS_IT_IS)
		st.stay = stay != 0;
	w = pack(&st);
	rc = retained_mem_write(mem, off, (const uint8_t *)&w, sizeof(w));
	return rc != 0 ? rc : st.from0;
#else
	(void)count;
	(void)stay;
	return -ENODEV;
#endif
}

int boot_state_count_start(void)
{
	return from0_change(ONE_MORE, AS_IT_IS);
}

int boot_state_set_from0(uint8_t count)
{
	int rc = from0_change(count, AS_IT_IS);

	return rc < 0 ? rc : 0;
}

int boot_state_clear_from0(bool stay)
{
	int rc = from0_change(0, stay);

	return rc < 0 ? rc : 0;
}

int boot_state_up(void)
{
	struct boot_state st;
	int rc = boot_state_get(&st);
	int n;

	if (rc != 0)
		return rc;
	if (st.fails == 0)
		return 0;
	n = st.fails;
	st.fails = 0;
	rc = boot_state_set(&st);
	return rc != 0 ? rc : n;
}

int boot_state_reboot_recovery(void)
{
	struct boot_state st;
	int rc = boot_state_get(&st);

	if (rc != 0)
		return rc;
	st.recovery = true;
	rc = boot_state_set(&st);
	if (rc != 0)
		return rc;
	LOG_INF("rebooting into JBM's recovery menu");
	sys_reboot(SYS_REBOOT_WARM);
	return 0;
}
