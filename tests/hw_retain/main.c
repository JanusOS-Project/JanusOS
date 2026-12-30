// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * What a reset keeps on the watch: the SRAM of the log RAM (the board's log_ram), as much of it
 * as tools/ramboot's first stage leaves alone, below 0x2005a000, and the RTC's BKP9R, which
 * neither the boot loader nor JBM touches. Loaded from RAM, it says what the
 * run before left there, puts its own pattern there, then on a line from the debug UART resets:
 *
 *   sys   a reset of the HCPU (sys_reboot()), as JBM's restart
 *   wdt   the watchdog's, the whole chip, as a hang
 *
 * after which the boot loader starts whatever the watch has, and this test is loaded
 * again to say what is left. Its lines are printk's, as the test runner on the serial line reads
 * them: "retain: reset cause C", "retain: sram run N kept" or "retain: sram lost, W of T words
 * wrong" after the first few wrong words, or "retain: sram nothing", and the same of "bkp9".
 */
#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/hwinfo.h>
#include <zephyr/drivers/uart.h>
#include <zephyr/drivers/watchdog.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/printk.h>
#include <zephyr/sys/reboot.h>
#include <zephyr/sys/sys_io.h>

#include <string.h>

#define SRAM_AT DT_REG_ADDR(DT_NODELABEL(log_ram))
/* Up to tools/ramboot/stage1's code (its app.overlay) */
#define SRAM_END 0x2005a000U
#define WORDS	 ((SRAM_END - SRAM_AT) / 4)
#define MAGIC	 0x52544e31U /* "RTN1" */
/* The RTC's BKP9R: the backup registers at 0x30 of the RTC (hk10promax.dtsi) */
#define BKP9R	  (DT_REG_ADDR(DT_NODELABEL(rtc)) + 0x30 + 9 * 4)
#define BKP_MAGIC 0x9b000000U

static const struct device *const s_uart = DEVICE_DT_GET(DT_CHOSEN(zephyr_console));

/* The pattern of run n: each word its own, and the run's */
static uint32_t word(uint32_t n, uint32_t i)
{
	return (i * 0x9e3779b9U) ^ (n << 16) ^ 0x5a5a5a5aU;
}

static void check_sram(volatile uint32_t *p)
{
	uint32_t n = p[1], wrong = 0;

	if (p[0] != MAGIC) {
		printk("retain: sram nothing (0x%08x)\n", p[0]);
		return;
	}
	for (uint32_t i = 2; i < WORDS; i++) {
		if (p[i] == word(n, i))
			continue;
		/* The first few, by address: what else writes there */
		if (wrong++ < 4)
			printk("retain: sram 0x%08x is 0x%08x\n", (uint32_t)(uintptr_t)&p[i], p[i]);
	}
	if (wrong)
		printk("retain: sram lost, %u of %u words wrong, run %u\n", wrong, WORDS - 2, n);
	else
		printk("retain: sram run %u kept, %u bytes\n", n, WORDS * 4);
}

static uint32_t put_sram(volatile uint32_t *p)
{
	uint32_t n = p[0] == MAGIC ? p[1] + 1 : 1;

	for (uint32_t i = 2; i < WORDS; i++)
		p[i] = word(n, i);
	p[1] = n;
	p[0] = MAGIC;
	return n;
}

static void wdt_reset(void)
{
	const struct device *wdt = DEVICE_DT_GET(DT_ALIAS(watchdog0));
	struct wdt_timeout_cfg cfg = {
		.window = { .min = 0, .max = 1000 },
		.flags = WDT_FLAG_RESET_SOC,
	};

	if (!device_is_ready(wdt) || wdt_install_timeout(wdt, &cfg) < 0 || wdt_setup(wdt, 0) < 0) {
		printk("retain: no watchdog\n");
		return;
	}
	printk("retain: watchdog set, hanging\n");
	k_busy_wait(2000);
	(void)irq_lock();
	for (;;)
		arch_nop();
}

int main(void)
{
	volatile uint32_t *p = (volatile uint32_t *)SRAM_AT;
	uint32_t cause = 0, bkp = sys_read32(BKP9R), n;
	char line[8];
	size_t len = 0;
	uint8_t c;

	(void)hwinfo_get_reset_cause(&cause);
	printk("retain: reset cause 0x%08x\n", cause);
	check_sram(p);
	if ((bkp & 0xff000000U) == BKP_MAGIC)
		printk("retain: bkp9 run %u kept\n", bkp & 0xffffffU);
	else
		printk("retain: bkp9 nothing (0x%08x)\n", bkp);
	n = put_sram(p);
	sys_write32(BKP_MAGIC | n, BKP9R);
	printk("retain: run %u put, waiting for sys or wdt\n", n);
	for (int64_t end = k_uptime_get() + 60000; k_uptime_get() < end;) {
		/* Polled without sleeping: the UART keeps no more than a byte or so */
		if (uart_poll_in(s_uart, &c) != 0)
			continue;
		if (c != '\n' && c != '\r') {
			if (len + 1 < sizeof(line))
				line[len++] = (char)c;
			continue;
		}
		line[len] = '\0';
		len = 0;
		if (!strcmp(line, "sys")) {
			printk("retain: resetting\n");
			k_busy_wait(2000);
			sys_reboot(SYS_REBOOT_COLD);
		} else if (!strcmp(line, "wdt")) {
			wdt_reset();
		}
	}
	printk("retain: no reset asked\n");
	return 0;
}
