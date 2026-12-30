// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Run the SoC's time conversion and input deduplication on QEMU.
 */
#include "../../ports/power.h"
#include "sf32lb52x/pm_clock.h"
#include "sf32lb52x/pm_pins.h"
#include "sf32lb52x/pm_guard.h"
#include "sf32lb52x/pm_dvfs.h"
#include "sf32lb52x/dvfs.h"
#include "sf32lb52x/lcpu_nvds.h"

#ifdef CONFIG_SYSTEM_CLOCK_HW_CYCLES_PER_SEC_RUNTIME_UPDATE
#include <zephyr/kernel.h>
#include <zephyr/drivers/timer/cortex_m_systick.h>
#endif
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

static int failures;

static void check(bool ok, int line)
{
	if (!ok) {
		printf("timer failed at %d\n", line);
		failures++;
	}
}

#define CHECK(x) check((x), __LINE__)

static void accuracy(uint32_t rate)
{
	uint32_t rem = 0, now = UINT32_MAX - 15;
	uint64_t sum = 0;
	uint32_t total = 0;

	/* Alternate timer expiry and a pin early in the same interval. */
	for (int i = 0; i < 10000; i++) {
		uint32_t count = i & 1 ? 17 : sf32lb_alarm_ticks(1000000, rate);

		sum += sf32lb_elapsed_us(now, now + count, rate, &rem);
		now += count;
		total += count;
	}
	CHECK(sum == (uint64_t)total * 1000000000U / rate);
	CHECK(rem < rate);
	CHECK(sf32lb_alarm_ticks(UINT64_MAX, rate) <= 0xffffff);
	CHECK(sf32lb_alarm_ticks(0, rate) == 0);
	CHECK(sf32lb_alarm_ticks(1000000, rate) < rate / 1000);
}

static void test_limit(void)
{
	uint64_t wait = 55000000;
	uint32_t limit = 10000;

	CHECK(sf32lb_limit_wait(&wait, &limit));
	CHECK(wait == 10000 && limit == 0);
	/* It holds for one wait, never makes one longer, and also bounds an endless one. */
	wait = 55000000;
	CHECK(!sf32lb_limit_wait(&wait, &limit) && wait == 55000000);
	limit = 1000000;
	wait = 5000;
	CHECK(!sf32lb_limit_wait(&wait, &limit) && wait == 5000 && limit == 0);
	limit = 1000000;
	wait = UINT64_MAX;
	CHECK(sf32lb_limit_wait(&wait, &limit) && wait == 1000000);
}

static void test_single_shot(void)
{
	/* ENABLE and the new reload can be visible while the count still
	 * belongs to a stopped or interrupted shot. */
	CHECK(!sf32lb_shot_started(0, 0, 9, 484217));
	CHECK(!sf32lb_shot_started(947, 947, 2, 484217));
	CHECK(!sf32lb_shot_started(947, 948, 2, 484217));
	CHECK(!sf32lb_shot_started(947, 0, 2, 484217));
	CHECK(sf32lb_shot_started(0, 1, 0, 484217));
	CHECK(sf32lb_shot_started(1, 2, 4, 484217));
	CHECK(!sf32lb_shot_started(1, 2, 4, 2));
	CHECK(!sf32lb_shot_started(1, 2, 0, 5));
}

static void test_handoff(void)
{
	uint8_t loaded[SF32LB_PM_PROBE_BYTES], retained[SF32LB_PM_PROBE_BYTES];

	for (unsigned i = 0; i < sizeof(loaded); i++)
		loaded[i] = retained[i] = (uint8_t)(7U * i + 3U);
	CHECK(sf32lb_pm_same_image(loaded, retained));
	for (unsigned i = 0; i < sizeof(loaded); i++) {
		loaded[i] ^= 0x80;
		CHECK(!sf32lb_pm_same_image(loaded, retained));
		loaded[i] ^= 0x80;
	}
	CHECK(sf32lb_pm_same_image(loaded, retained));
	CHECK(SF32LB_PM_KERNEL == 11);
	CHECK(sf32lb_pm_stage_read(sf32lb_pm_stamp(SF32LB_PM_IMAGE)) == SF32LB_PM_IMAGE);

	for (unsigned i = 1; i < SF32LB_PM_STAGES; i++) {
		uint32_t word = sf32lb_pm_stamp(i);

		CHECK(sf32lb_pm_stage_read(word) == i);
		for (unsigned bit = 0; bit < 32; bit++)
			CHECK(!sf32lb_pm_stage_read(word ^ (1U << bit)));
	}
	CHECK(!sf32lb_pm_stage_read(sf32lb_pm_stamp(SF32LB_PM_STAGES)));
	CHECK(!sf32lb_pm_stage_read(0));
	CHECK(!sf32lb_pm_stage_read(UINT32_MAX));
	/* A short WFI must not turn into a second wait after clock recovery. */
	CHECK(sf32lb_pm_wait_result(9, 9, 0) == SF32LB_WAIT_WFI);
	CHECK(sf32lb_pm_wait_result(9, 3, 1) == (SF32LB_WAIT_WFI | (1U << 24)));
	CHECK(sf32lb_pm_wait_result(1, 3, 2) == (SF32LB_WAIT_WFI | (2U << 24) | 2));
	CHECK(sf32lb_pm_wait_result(0, SF32LB_WAIT_TICKS, UINT32_MAX) ==
	      (SF32LB_WAIT_WFI | SF32LB_WAIT_LP | SF32LB_WAIT_TICKS));
	CHECK(!(sf32lb_pm_wait_result(0, UINT32_MAX, 0) & SF32LB_WAIT_D1));
	CHECK(!sf32lb_pm_late_irq(0x20, 0x41));
	CHECK(sf32lb_pm_late_irq(0x80000004, 0xf0000005) == 0x80000004);
}

#ifdef CONFIG_SYSTEM_CLOCK_HW_CYCLES_PER_SEC_RUNTIME_UPDATE
static int simulate_rate(uint32_t old, uint32_t target, uint32_t *spent)
{
	/* A failed ramp still consumes three milliseconds. */
	*spent = old / 1000U * 3U;
	return target == old / 4U ? -EIO : 0;
}

static void test_retime(void)
{
	uint32_t hz = sys_clock_hw_cycles_per_sec();
	struct k_timer timer;
	uint32_t start;
	unsigned int key;

	CHECK(z_arm_systick_change_rate(0, simulate_rate) == -EINVAL);
	CHECK(z_arm_systick_change_rate(hz, NULL) == -EINVAL);
	k_timer_init(&timer, NULL, NULL);
	k_timer_start(&timer, K_MSEC(4), K_NO_WAIT);
	key = irq_lock();
	start = k_uptime_get_32();
	CHECK(!z_arm_systick_change_rate(hz / 2U, simulate_rate));
	CHECK(sys_clock_hw_cycles_per_sec() == hz / 2U);
	CHECK(z_arm_systick_change_rate(hz / 8U, simulate_rate) == -EIO);
	CHECK(sys_clock_hw_cycles_per_sec() == hz / 2U);
	CHECK(!z_arm_systick_change_rate(hz, simulate_rate));
	CHECK(sys_clock_hw_cycles_per_sec() == hz);
	CHECK(k_uptime_get_32() - start >= 9U);
	irq_unlock(key);
	k_msleep(2);
	CHECK(k_timer_status_get(&timer) == 1);
	k_timer_stop(&timer);
}
#endif

static void test_points(void)
{
	struct sf32lb_point p;

	CHECK(sf32lb_point_init(240, 0x0d0b, &p));
	CHECK(!p.low && p.buck == 15 && p.ldo == 13 && p.ram == SF32LB_RAM_S1);
	CHECK(p.hdiv == 1 && p.pdiv1 == 1 && p.pdiv2 == 6 && p.mpi == 288);
	CHECK(sf32lb_point_init(144, 0x0d0b, &p));
	CHECK(!p.low && p.buck == 13 && p.ldo == 11 && p.ram == SF32LB_RAM_S1);
	CHECK(p.hdiv == 1 && p.pdiv1 == 1 && p.pdiv2 == 6 && p.mpi == 240);
	CHECK(sf32lb_point_init(48, 0x0d0b, &p));
	CHECK(p.low && p.buck == 10 && p.ldo == 8 && p.ram == SF32LB_RAM_D1);
	CHECK(p.hdiv == 1 && !p.pdiv1 && p.pdiv2 == 4 && p.mpi == 48);
	CHECK(sf32lb_point_init(24, 0x0d0b, &p));
	CHECK(p.low && p.buck == 9 && p.ldo == 6 && p.ram == 0x100330);
	CHECK(p.hdiv == 2 && !p.pdiv1 && p.pdiv2 == 4 && p.mpi == 48);
	CHECK(sf32lb_point_init(24, 0x0c09, &p) && p.ldo == 4);
	CHECK(!sf32lb_point_init(24, 0, &p));
	CHECK(!sf32lb_point_init(24, 0x0d05, &p));
	CHECK(!sf32lb_point_init(48, 0x100b, &p));
	CHECK(!sf32lb_point_init(144, 0x0b0b, &p));
	CHECK(!sf32lb_point_init(240, 0x0a0b, &p));
	CHECK(!sf32lb_point_init(0, 0x0d0b, &p));
	CHECK(!sf32lb_point_init(96, 0x0d0b, &p));
}

static void test_supply(void)
{
	for (unsigned int s0 = 0; s0 <= 16; ++s0) {
		int expected = s0 > 3 && s0 <= 15 ? s0 - 3 : 0;

		CHECK(sf32lb_d1_step(0xd00 | s0, 15, 13, SF32LB_RAM_S1) == expected);
	}
	CHECK(!sf32lb_d1_step(0, 15, 13, SF32LB_RAM_S1));
	CHECK(!sf32lb_d1_step(0xb, 15, 0, SF32LB_RAM_S1));
	CHECK(!sf32lb_d1_step(0xd0b, 15, 11, SF32LB_RAM_S1));
	CHECK(!sf32lb_d1_step(0xd0b, 13, 13, SF32LB_RAM_S1));
	CHECK(!sf32lb_d1_step(0xd0b, 15, 13, SF32LB_RAM_D1));
}

static void test_controller(void)
{
	uint8_t config[512] = { 0x53, 0x44, 0x56, 0x4e, 10, 0, 0,    0, 0x0d,
				2,    0x94, 0x11, 0x15, 1,  1, 0x12, 1, 1 };
	struct sf32lb_nvds_tags tags;

	CHECK(sf32lb_nvds_scan(config, &tags) == 0);
	CHECK(tags.advance_us == 4500 && tags.extended == 1);
	config[4] = 7;
	CHECK(sf32lb_nvds_scan(config, &tags) == 0 && tags.extended == -1);
	config[4] = 9;
	CHECK(sf32lb_nvds_scan(config, &tags) == -EBADMSG);
	CHECK(!tags.valid && tags.advance_us == -1 && tags.extended == -1);
	config[5] = 2;
	CHECK(sf32lb_nvds_scan(config, &tags) == -EBADMSG);
	config[5] = 0;
	config[4] = 10;
	config[6] = 1;
	CHECK(sf32lb_nvds_scan(config, &tags) == -EBADMSG);
	config[6] = 0;
	config[12] = 0x12;
	CHECK(sf32lb_nvds_scan(config, &tags) == -EBADMSG);
	config[12] = 0x15;
	config[0] = 0;
	CHECK(sf32lb_nvds_scan(config, &tags) == -EBADMSG);
}

static void test_controller_profile(void)
{
	static uint8_t ram[SF32LB_NVDS_SIZE], initial[SF32LB_NVDS_SIZE];
	static const uint8_t header[] = { 0x53, 0x44, 0x56, 0x4e, 4, 0, 0, 0, 0xee, 2, 1, 2 };
	struct sf32lb_nvds_tags old, tags;
	struct sf32lb_nvds_request query = { 0 };
	struct sf32lb_nvds_request rc = { .advance_us = 4500, .halted = true };
	struct sf32lb_nvds_request full = { .advance_us = 4500, .extended = true };

	/* The local status fields gate even the first remote register load. */
	for (unsigned rev = 0; rev < 16; rev++)
		for (unsigned flags = 0; flags < 4; flags++) {
			int expected = rev != 3 ? -ENOTSUP : flags == 3 ? 0 : -EBUSY;

			CHECK(sf32lb_nvds_access(rev, flags & 1, flags & 2) == expected);
		}

	/* A running controller cannot be inspected, even in read-only mode. */
	CHECK(sf32lb_nvds_update(NULL, &query, &old, &tags) == -EBUSY);
	CHECK(sf32lb_nvds_update(NULL, &full, &old, &tags) == -EBUSY);
	memcpy(ram, header, sizeof(header));
	memcpy(initial, ram, sizeof(ram));
	CHECK(!old.valid && !tags.valid);
	query.halted = true;
	CHECK(sf32lb_nvds_update(ram, &query, &old, &tags) == 0);
	CHECK(old.valid && tags.valid && old.advance_us == -1 && tags.extended == -1);
	query.extended = true;
	CHECK(sf32lb_nvds_update(ram, &query, &old, &tags) == -EINVAL);
	full.halted = true;
	full.crystal = true;
	CHECK(sf32lb_nvds_update(ram, &full, &old, &tags) == -ENOTSUP);
	CHECK(old.valid && tags.valid);
	full.crystal = false;
	CHECK(!memcmp(ram, initial, sizeof(ram)));
	CHECK(sf32lb_nvds_update(ram, &rc, &old, &tags) == 0);
	CHECK(old.advance_us == -1 && old.extended == -1);
	CHECK(tags.advance_us == 4500 && tags.extended == -1);
	CHECK(sf32lb_nvds_update(ram, &full, &old, &tags) == 0);
	CHECK(old.advance_us == 4500 && old.extended == -1);
	CHECK(!memcmp(ram + 8, header + 8, 4));
	CHECK(tags.advance_us == 4500 && tags.extended == 1);
	CHECK(ram[4] == 11 && !ram[5]);
	memcpy(initial, ram, sizeof(ram));
	CHECK(sf32lb_nvds_update(ram, &full, &old, &tags) == 0);
	CHECK(!memcmp(ram, initial, sizeof(ram)));

	ram[18] = 0;
	memcpy(initial, ram, sizeof(ram));
	CHECK(sf32lb_nvds_update(ram, &full, &old, &tags) == -EEXIST);
	CHECK(tags.extended == 0 && !memcmp(ram, initial, sizeof(ram)));
	ram[18] = 1;
	ram[14] = 0;
	memcpy(initial, ram, sizeof(ram));
	CHECK(sf32lb_nvds_update(ram, &rc, &old, &tags) == -EEXIST);
	CHECK(!memcmp(ram, initial, sizeof(ram)));

	/* A conflicting extension rejects even the missing advance. */
	memcpy(ram, header, sizeof(header));
	ram[8] = SF32LB_NVDS_EXTENDED;
	ram[9] = 1;
	ram[10] = 0;
	ram[4] = 3;
	memcpy(initial, ram, sizeof(ram));
	CHECK(sf32lb_nvds_update(ram, &full, &old, &tags) == -EEXIST);
	CHECK(tags.valid && tags.advance_us == -1 && tags.extended == 0);
	CHECK(!memcmp(ram, initial, sizeof(ram)));
	CHECK(sf32lb_nvds_update(ram, &rc, &old, &tags) == 0);
	CHECK(tags.advance_us == 4500 && tags.extended == 0);

	/* Cross the low length byte and fill the last available byte.
	 * A second record one byte longer must reject both additions.
	 */
	for (unsigned len = 249; len <= 498; len++) {
		memset(ram, 0, sizeof(ram));
		memcpy(ram, header, sizeof(header));
		ram[4] = len & 0xff;
		ram[5] = len >> 8;
		ram[9] = 245;
		ram[255] = 0xef;
		ram[256] = len - 249;
		memcpy(initial, ram, sizeof(ram));
		CHECK(sf32lb_nvds_update(ram, &full, &old, &tags) == (len <= 497 ? 0 : -ENOSPC));
		if (len > 497) {
			CHECK(!memcmp(ram, initial, sizeof(ram)));
			continue;
		}
		CHECK(!memcmp(ram + 8, initial + 8, len));
		CHECK(sf32lb_nvds_scan(ram, &tags) == 0);
		CHECK(tags.advance_us == 4500 && tags.extended == 1);
	}
	ram[6] = 1;
	memcpy(initial, ram, sizeof(ram));
	CHECK(sf32lb_nvds_update(ram, &full, &old, &tags) == -EBADMSG);
	CHECK(!old.valid && !tags.valid);
	CHECK(!memcmp(ram, initial, sizeof(ram)));
}

int main(void)
{
	struct wake_edges edges = { .pending = PORT_CROWN | PORT_LOWER, .at = UINT32_MAX - 4 };
	uint32_t rem = 0;
	uint32_t pins = sf32lb_aon_mask(26) | sf32lb_aon_mask(27) | sf32lb_aon_mask(34) |
			sf32lb_aon_mask(38) | sf32lb_aon_mask(43);

	test_controller();
	test_controller_profile();
	test_single_shot();
	test_limit();
	test_handoff();
#ifdef CONFIG_SYSTEM_CLOCK_HW_CYCLES_PER_SEC_RUNTIME_UPDATE
	test_retime();
#endif
	test_points();
	test_supply();
	/* A declined handoff can spend most of its time in runtime idle.
	 * Account for the prepare cost once, also across a GTIMER wrap. */
	CHECK(sf32lb_handoff_us(100, 1100, 10000000, 97300) == 2700);
	CHECK(sf32lb_handoff_us(UINT32_MAX - 99, 900, 10000000, 97300) == 2700);
	CHECK(sf32lb_handoff_us(100, 127, 10000000, 0) == 2700);
	CHECK(sf32lb_handoff_us(100, 127, 10000000, 2701) == 0);

	CHECK(sf32lb_alarm_ticks(500, 10000000) == 0);
	CHECK(sf32lb_alarm_ticks(600, 10000000) == 1);
	CHECK(sf32lb_alarm_ticks(1000000, 10000000) == 9995);
	accuracy(9685321);
	accuracy(32768000);
	CHECK(!sf32lb_aon_mask(23) && !sf32lb_aon_mask(45));
	CHECK(sf32lb_aon_mask(24) == 1 && sf32lb_aon_mask(44) == (1U << 20));
	CHECK(sf32lb_gpio_bank(pins, 0) == ((1U << 26) | (1U << 27)));
	CHECK(sf32lb_gpio_bank(pins, 32) == (4U | 64U | 2048U));
	CHECK(sf32lb_gpio_bank(0, 32) == 0);
	CHECK(sf32lb_edge_mode(false, true) == 2);
	CHECK(sf32lb_edge_mode(true, false) == 3);
	CHECK(sf32lb_edge_mode(true, true) == 4);
	CHECK(sf32lb_rate_mhz(98000, 10000) == 9800000);
	CHECK(sf32lb_rate_mhz(32768, 1000) == 32768000);
	CHECK(sf32lb_rate_mhz(0, 10000) == 0);
	CHECK(sf32lb_rate_mhz(980, 100) == 0);
	CHECK(sf32lb_recheck_rate(0, 980, 100) == 0);
	CHECK(sf32lb_recheck_rate(9800000, 980, 100) == 9800000);
	CHECK(sf32lb_recheck_rate(9800000, 4901, 500) == 9800000);
	CHECK(sf32lb_recheck_rate(9800000, 966, 99) == 0);
	CHECK(sf32lb_recheck_rate(9800000, 0, 500) == 0);
	CHECK(sf32lb_recheck_rate(9800000, UINT32_MAX, 500) == 0);
	CHECK(sf32lb_recheck_rate(9800000, 16384, 500) == 0);
	CHECK(sf32lb_recheck_rate(9800000, 32768, 1000) == 32768000);
	CHECK(sf32lb_rate_mhz(UINT32_MAX, 10000) == 0);
	CHECK(sf32lb_elapsed_us(UINT32_MAX - 8, 1, 10000000, &rem) == 1000);
	CHECK(wake_duplicate(&edges, PORT_CROWN, 20, 60));
	CHECK(!wake_duplicate(&edges, PORT_CROWN, 22, 60));
	CHECK(!wake_duplicate(&edges, PORT_LOWER, 120, 60));
	CHECK(edges.pending == 0);
	printf("%d failure(s)\n", failures);
	exit(failures != 0);
}
