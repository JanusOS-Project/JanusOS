// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The first stage for an image in the HK10's PSRAM. sftool starts it from the SRAM as its stub;
 * it stops the watchdogs, and then takes from the debug UART, which tools/ramboot/send.py writes
 * to:
 *
 *   header   "JRB1", then three little-endian words: the flags (none yet, 0), the image's
 *            length, its CRC-32
 *   answer   the PSRAM tested: "OK <size> <clk>", or "ERR <why>"
 *   image    in chunks of CHUNK bytes, the last one shorter, each answered by an ACK byte once
 *            it is in the PSRAM, a NAK when bytes stopped coming within the chunk
 *   end      the CRC-32 of what was written, read back from the PSRAM: "GO" and the jump, or
 *            "ERR crc", after which a new header may come
 *
 * The image is a Zephyr image linked to run from the PSRAM's code bus, its vector table first:
 * at its bottom, 0x10000000, as JBM is, or ending at its top, as JanusOS is
 * (boards/hk/hk10promax/psram.ld), which its reset vector tells. It is received at the bottom,
 * through the system bus at 0x60000000, moved to the top if it runs there, and started as a reset
 * would, with
 * the interrupts masked by nothing but all of them disabled, the caches flushed, and on the
 * main stack its vector table gives. Nothing is written to the NAND.
 *
 * The PSRAM is set up at boot by its driver (drivers/memc/memc_sf32lb_psram.c), from the
 * board's devicetree: its pads, its supply and MPI1's clock.
 */

#include <zephyr/device.h>
#include <zephyr/drivers/clock_control/sf32lb.h>
#include <zephyr/drivers/uart.h>
#include <zephyr/cache.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/sys/crc.h>
#include <zephyr/sys/printk.h>

#include <string.h>

#include <register.h>

#define WDT_CMD_STOP 0x34U

#define PSRAM_SBUS 0x60000000U
#define PSRAM_CBUS 0x10000000U
/* The code bus's window: an image larger than this does not run from it */
#define IMAGE_MAX (4U * 1024U * 1024U)

#define MAGIC 0x3142524aU /* "JRB1" */
#define CHUNK 4096U
#define ACK   0x06
#define NAK   0x15

/* Polls of the UART with no byte before a chunk counts as cut short, about 50 ms */
#define CHUNK_IDLE_POLLS 1000000U

#define PSRAM_NODE  DT_NODELABEL(mpi1)
#define PSRAM_BYTES (DT_PROP(PSRAM_NODE, size) / 8U)

static const struct device *const uart = DEVICE_DT_GET(DT_CHOSEN(zephyr_console));
static const struct device *const psram = DEVICE_DT_GET(PSRAM_NODE);
static const struct sf32lb_clock_dt_spec psram_clock = SF32LB_CLOCK_DT_SPEC_GET(PSRAM_NODE);
static uint8_t chunk[CHUNK];

static void putbyte(uint8_t c)
{
	uart_poll_out(uart, c);
}

/* Read @p len bytes; false when none comes for @p idle_polls polls, 0 for no limit */
static bool read_bytes(uint8_t *buf, size_t len, uint32_t idle_polls)
{
	for (size_t i = 0; i < len; i++) {
		uint32_t polls = 0;
		unsigned char c;

		while (uart_poll_in(uart, &c) != 0) {
			if (idle_polls && ++polls == idle_polls) {
				return false;
			}
		}
		buf[i] = c;
	}
	return true;
}

/*
 * Wait for the header's magic, sliding over what comes before it: sftool's last bytes, a
 * terminal's. Says it is waiting once a second meanwhile.
 */
static void wait_magic(void)
{
	uint32_t window = 0;
	int64_t next = 0;

	for (;;) {
		unsigned char c;

		if (k_uptime_get() >= next) {
			printk("stage1: ready\n");
			next = k_uptime_get() + 1000;
		}
		if (uart_poll_in(uart, &c) != 0) {
			continue;
		}
		window = (window >> 8) | ((uint32_t)c << 24);
		if (window == MAGIC) {
			return;
		}
	}
}

/*
 * Write a pattern of the address over the whole PSRAM, one word every 4 KB, and read it back
 * through the cache, flushed and invalidated in between; the number of words that differ.
 */
static uint32_t psram_test(uint32_t size)
{
	volatile uint32_t *p = (volatile uint32_t *)PSRAM_SBUS;
	uint32_t bad = 0;

	for (uint32_t off = 0; off < size; off += 4096) {
		p[off / 4] = off ^ 0xa5c3f00fU;
		p[off / 4 + 1] = ~off;
	}
	sys_cache_data_flush_and_invd_all();
	for (uint32_t off = 0; off < size; off += 4096) {
		if (p[off / 4] != (off ^ 0xa5c3f00fU) || p[off / 4 + 1] != ~off) {
			bad++;
		}
	}
	return bad;
}

/* How long reading 256 KB of the PSRAM through the cache takes, in microseconds */
static uint32_t psram_read_us(void)
{
	const volatile uint32_t *p = (const volatile uint32_t *)PSRAM_SBUS;
	uint32_t start;

	sys_cache_data_flush_and_invd_all();
	start = k_cycle_get_32();
	for (uint32_t i = 0; i < 256U * 1024U / 4U; i += 8) {
		(void)p[i];
	}
	return k_cyc_to_us_floor32(k_cycle_get_32() - start);
}

/*
 * Start the image as a reset would: every interrupt disabled and cleared, SysTick stopped, the
 * caches clean, then on the main stack (Zephyr's thread runs on the process stack, with stack
 * limits) the image's own stack and reset vector. Not to return.
 */
static FUNC_NORETURN void jump(uint32_t base)
{
	uint32_t sp = sys_read32(base);
	uint32_t pc = sys_read32(base + 4);

	(void)irq_lock();
	SysTick->CTRL = 0;
	SCB->ICSR = SCB_ICSR_PENDSTCLR_Msk | SCB_ICSR_PENDSVCLR_Msk;
	for (size_t i = 0; i < ARRAY_SIZE(NVIC->ICER); i++) {
		NVIC->ICER[i] = 0xffffffffU;
		NVIC->ICPR[i] = 0xffffffffU;
	}
	sys_cache_data_flush_all();
	sys_cache_instr_invd_all();
	SCB->VTOR = base;
	__DSB();
	__ISB();

	__asm__ volatile("msr psplim, %[zero]\n"
			 "msr msplim, %[zero]\n"
			 "msr control, %[zero]\n"
			 "isb\n"
			 "msr msp, %[sp]\n"
			 "msr basepri, %[zero]\n"
			 "cpsie i\n"
			 "bx %[pc]\n"
			 :
			 : [zero] "r"(0), [sp] "r"(sp), [pc] "r"(pc | 1U)
			 : "memory");
	CODE_UNREACHABLE;
}

/* Take the image after its header into the PSRAM; false when a chunk is cut short */
static bool receive(uint32_t len)
{
	uint8_t *dst = (uint8_t *)PSRAM_SBUS;

	for (uint32_t off = 0; off < len; off += CHUNK) {
		uint32_t n = MIN(CHUNK, len - off);

		if (!read_bytes(chunk, n, CHUNK_IDLE_POLLS)) {
			putbyte(NAK);
			return false;
		}
		memcpy(dst + off, chunk, n);
		putbyte(ACK);
	}
	return true;
}

/*
 * Where the image received at the bottom runs: there, or ending at the top of the PSRAM, where
 * it is moved to, as its reset vector says
 */
static uint32_t place(uint32_t len)
{
	uint32_t top = PSRAM_CBUS + PSRAM_BYTES - len;
	uint32_t pc = sys_read32(PSRAM_SBUS + 4) & ~1U;

	if (pc < top || pc >= PSRAM_CBUS + PSRAM_BYTES)
		return PSRAM_CBUS;
	memmove((void *)(PSRAM_SBUS + PSRAM_BYTES - len), (const void *)PSRAM_SBUS, len);
	sys_cache_data_flush_and_invd_all();
	return top;
}

int main(void)
{
	uint32_t wdt1 = hwp_wdt1->WDT_SR;
	uint32_t iwdt = hwp_iwdt->WDT_SR;
	uint32_t clk = 0;

	hwp_wdt1->WDT_CCR = WDT_CMD_STOP;
	hwp_iwdt->WDT_CCR = WDT_CMD_STOP;
	printk("stage1: wdt1 sr %08x iwdt sr %08x, rcc csr %08x, cpu %u Hz\n", wdt1, iwdt,
	       hwp_hpsys_rcc->CSR, sys_clock_hw_cycles_per_sec());
	(void)sf32lb_clock_control_get_rate_dt(&psram_clock, &clk);

	for (;;) {
		uint8_t hdr[12];
		uint32_t flags, len, crc, got, at;

		wait_magic();
		if (!read_bytes(hdr, sizeof(hdr), CHUNK_IDLE_POLLS)) {
			printk("ERR header\n");
			continue;
		}
		flags = sys_get_le32(hdr);
		len = sys_get_le32(hdr + 4);
		crc = sys_get_le32(hdr + 8);
		if (len < 8 || len > IMAGE_MAX) {
			printk("ERR length %u\n", len);
			continue;
		}

		if (flags != 0) {
			printk("ERR flags %08x\n", flags);
			continue;
		}
		if (!device_is_ready(psram)) {
			printk("ERR psram not set up\n");
			continue;
		}
		got = psram_test(PSRAM_BYTES);
		if (got) {
			printk("ERR psram test, %u words wrong\n", got);
			continue;
		}
		printk("OK %u B clk %u Hz csr %08x, 256 KB in %u us\n", (unsigned int)PSRAM_BYTES,
		       clk, hwp_hpsys_rcc->CSR, psram_read_us());

		if (!receive(len)) {
			printk("ERR chunk\n");
			continue;
		}
		sys_cache_data_flush_and_invd_all();
		got = crc32_ieee((const uint8_t *)PSRAM_SBUS, len);
		if (got != crc) {
			printk("ERR crc %08x, not %08x\n", got, crc);
			continue;
		}
		at = place(len);
		printk("GO at %08x sp %08x pc %08x\n", at, sys_read32(at), sys_read32(at + 4));
		k_busy_wait(2000);
		jump(at);
	}

	return 0;
}
