// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Starting JanusOS, or JBM on trial, from its slot or from the RAM, see boot/boot.h.
 *
 * On the watch both programs run from the PSRAM, where the boot loader copies a slot's
 * program, and each goes where it is linked (boot/place.h): JBM at the bottom, JanusOS
 * at the top, in the room JBM's data stops short of, the stage. A program is read into
 * the stage and checked there, JanusOS into its place at the stage's end, and started by a few
 * instructions run from the board's boot_tramp in the SRAM, that copy a new JBM over the
 * running one first, then start the program as a reset would.
 *
 * QEMU reports the selected program through semihosting. The RAM-load
 * test build stages and checks the bytes before reporting the handoff.
 * Where the devicetree has a boot_handoff, the host leaves the handoff there
 * for the program it starts, as the watch's trampoline does in the SRAM.
 */
#include "boot/boot.h"
#include "boot/layout.h"

#include <zephyr/devicetree.h>
#include <zephyr/kernel.h>
#include <zephyr/linker/section_tags.h>
#include <zephyr/logging/log.h>
#include <zephyr/storage/flash_map.h>
#include <zephyr/sys/crc.h>

#include <errno.h>
#include <string.h>

LOG_MODULE_DECLARE(boot, CONFIG_JANUS_BOOT_LOG_LEVEL);

#include "boot/place.h"

#if DT_NODE_HAS_STATUS_OKAY(DT_NODELABEL(boot_handoff))
#include <zephyr/device.h>
#include <zephyr/retention/retention.h>
#endif

/* The first of the handoff's two words; the second is the slot, an enum boot_target */
#define HANDOFF_MAGIC 0x4a48444fU

#if defined(CONFIG_SEMIHOST)
#include <zephyr/arch/common/semihost.h>

#define SYS_EXIT_EXTENDED	    0x20
#define ADP_STOPPED_APPLICATIONEXIT 0x20026

static _Noreturn void report_handoff(bool jbm)
{
	uintptr_t block[2] = { ADP_STOPPED_APPLICATIONEXIT, jbm ? BOOT_EXIT_JBM : BOOT_EXIT_TRIAL };

	semihost_exec(SYS_EXIT_EXTENDED, block);
	for (;;)
		k_cpu_idle();
}
#elif defined(CONFIG_SOC_SERIES_SF32LB52X)
#include <zephyr/cache.h>
#include <zephyr/linker/linker-defs.h>

#include <cmsis_core.h>

/*
 * The PSRAM programs run from (boards/hk/hk10promax/psram.ld), on the system bus, where they are
 * written, and on the code bus, where they run
 */
#define PS_NODE	   DT_NODELABEL(psram)
#define PS_SBUS	   DT_REG_ADDR(PS_NODE)
#define PS_CBUS	   DT_REG_ADDR(DT_NODELABEL(psram_code))
#define PS_SIZE	   DT_REG_SIZE(PS_NODE)
#define TO_SBUS(a) ((a) - PS_CBUS + PS_SBUS)
/* The stage: JanusOS's room at the top, a code slot's */
#define STAGE_SIZE DT_REG_SIZE(DT_NODELABEL(code_a_partition))
#define STAGE_AT   (PS_SBUS + PS_SIZE - STAGE_SIZE)
/*
 * The trampoline's place in the SRAM, the board's boot_tramp; its last two words the handoff,
 * which says to the program started whether it is a slot's, and which
 */
#define TRAMP_AT   DT_REG_ADDR(DT_NODELABEL(boot_tramp))
#define TRAMP_SIZE (DT_REG_SIZE(DT_NODELABEL(boot_tramp)) - 8)
#define HANDOFF	   ((volatile uint32_t *)(TRAMP_AT + TRAMP_SIZE))
#define START_FROM_RAM
#endif

#if defined(START_FROM_RAM)
/* Where programs go, the watch's PSRAM */
static const struct boot_psram s_psram = {
	.at = PS_CBUS,
	.size = PS_SIZE,
	.jbm = DT_REG_SIZE(DT_NODELABEL(jbm_a_partition)),
	.janus = DT_REG_SIZE(DT_NODELABEL(code_a_partition)),
};
#endif

/* Whether slot is JBM's, A or B */
static bool is_jbm(uint8_t slot)
{
	return slot == BOOT_TARGET_JBM_A || slot == BOOT_TARGET_JBM_B;
}

void *boot_stage(size_t *size)
{
#if defined(START_FROM_RAM)
	/* Only where the program's RAM stops short of it, as JBM's linker script has it */
	*size = (uintptr_t)__kernel_ram_end <= STAGE_AT ? STAGE_SIZE : 0;
	return (void *)STAGE_AT;
#elif defined(CONFIG_BOARD_MPS2_AN521_CPU0_JANUS) && defined(CONFIG_JBM_RAM_LOAD)
	static uint8_t stage[DT_REG_SIZE(DT_NODELABEL(code_a_partition))] __aligned(8) __noinit;

	*size = sizeof(stage);
	return stage;
#else
	/* None: a program in its slot is checked a page at a time, and never started from RAM */
	*size = 0;
	return NULL;
#endif
}

/* boot_image_check(), saying why a program does not go where it runs if say */
static int placed(const void *head, size_t len, bool jbm, bool say)
{
#if defined(START_FROM_RAM)
	uint32_t at;
	int rc;

	rc = boot_place(&s_psram, head, len, jbm, &at);
	if (rc == -ENOEXEC && say)
		LOG_ERR("%s of %u bytes not linked to run at 0x%08x, where it goes",
			jbm ? "jbm" : "janus", (unsigned int)len, at);
	return rc;
#else
	ARG_UNUSED(head);
	ARG_UNUSED(jbm);
	ARG_UNUSED(say);
	return len < 8 ? -EINVAL : 0;
#endif
}

int boot_image_check(const void *head, size_t len, bool jbm)
{
	return placed(head, len, jbm, true);
}

int boot_image_where(const void *head, size_t len, bool *jbm)
{
	int rc = placed(head, len, false, false);

	*jbm = false;
	if (rc != -ENOEXEC)
		return rc;
	rc = placed(head, len, true, false);
	*jbm = rc == 0;
	if (rc == -ENOEXEC)
		LOG_ERR("a program of %u bytes linked to run neither at the top nor at the bottom",
			(unsigned int)len);
	return rc;
}

#ifdef START_FROM_RAM
/*
 * The trampoline, copied to TRAMP_AT and run from there, as what it copies over is the program
 * calling it: r0 the destination on the system bus, r1 the source, r2 the length, a multiple of 4
 * and not 0, r3 the program on the code bus. It copies, invalidates the I-cache, takes the
 * program's vector table, then on the main stack, with no stack limits, privileged, as at reset,
 * jumps to its reset vector. Constants are built with movw/movt: no literal pool to copy along.
 */
__asm__(".section .rodata.boot_tramp,\"a\"\n"
	".balign 4\n"
	".syntax unified\n"
	".thumb\n"
	"boot_tramp:\n"
	"1:	ldr r12, [r1], #4\n"
	"	str r12, [r0], #4\n"
	"	subs r2, r2, #4\n"
	"	bhi 1b\n"
	"	dsb\n"
	/* SCB->ICIALLU */
	"	movw r12, #0xef50\n"
	"	movt r12, #0xe000\n"
	"	movs r0, #0\n"
	"	str r0, [r12]\n"
	/* SCB->VTOR */
	"	movw r12, #0xed08\n"
	"	movt r12, #0xe000\n"
	"	str r3, [r12]\n"
	"	dsb\n"
	"	isb\n"
	"	ldr r1, [r3, #4]\n"
	"	ldr r2, [r3]\n"
	"	msr psplim, r0\n"
	"	msr msplim, r0\n"
	"	msr control, r0\n"
	"	isb\n"
	"	msr msp, r2\n"
	"	msr basepri, r0\n"
	"	cpsie i\n"
	"	bx r1\n"
	"boot_tramp_end:\n"
	".previous\n");

extern const uint8_t boot_tramp[], boot_tramp_end[];

/*
 * Start the program at image, len bytes, at at on the code bus, the handoff saying slot: every
 * interrupt disabled and cleared, SysTick stopped, the MPU off and the D-cache cleaned and off,
 * then the trampoline
 */
static FUNC_NORETURN void run(const void *image, size_t len, uint32_t at, uint8_t slot)
{
	void (*tramp)(uint32_t, const void *, uint32_t, uint32_t) = (void *)(TRAMP_AT | 1U);

	(void)irq_lock();
	SysTick->CTRL = 0;
	SCB->ICSR = SCB_ICSR_PENDSTCLR_Msk | SCB_ICSR_PENDSVCLR_Msk;
	for (size_t i = 0; i < ARRAY_SIZE(NVIC->ICER); i++) {
		NVIC->ICER[i] = 0xffffffffU;
		NVIC->ICPR[i] = 0xffffffffU;
	}
	MPU->CTRL = 0;
	__DSB();
	__ISB();
	memcpy((void *)TRAMP_AT, boot_tramp, boot_tramp_end - boot_tramp);
	HANDOFF[0] = HANDOFF_MAGIC;
	HANDOFF[1] = slot;
	/* Copied uncached, so that the code bus fetches what was written */
	sys_cache_data_disable();
	tramp(TO_SBUS(at), image, ROUND_UP(len, 4), at);
	CODE_UNREACHABLE;
}
#endif

/*
 * Start the program in the stage, as slot's, BOOT_TARGET_NONE for none; JBM whether it is
 * a JBM, for what is said, and a simulator's exit
 */
static int start(const void *image, size_t len, uint8_t slot, bool jbm)
{
	const char *what = jbm ? "jbm" : "janus";
	size_t stage;

	boot_stage(&stage);
	if (len < 8 || len > stage)
		return -EINVAL;
#if defined(START_FROM_RAM)
	uint32_t at;
	int rc = boot_image_check(image, len, jbm);

	if (rc != 0)
		return rc;
	(void)boot_place(&s_psram, image, len, jbm, &at);
	if ((size_t)(boot_tramp_end - boot_tramp) > TRAMP_SIZE)
		return -ENOSPC;
	/*
	 * JanusOS in its place, at the stage's end, where the trampoline copies it onto itself: it
	 * came into the stage from its start
	 */
	if (!jbm && image != (const void *)TO_SBUS(at)) {
		memmove((void *)TO_SBUS(at), image, len);
		image = (const void *)TO_SBUS(at);
	}
	LOG_INF("%s from RAM, %u bytes at 0x%08x", what, (unsigned int)len, at);
	/* The line out before the UART's clock goes with the program */
	k_busy_wait(2000);
	run(image, len, at, slot);
#elif defined(CONFIG_SEMIHOST)
	ARG_UNUSED(image);
	ARG_UNUSED(slot);
	LOG_INF("%s from RAM, %u bytes", what, (unsigned int)len);
	report_handoff(jbm);
#else
	ARG_UNUSED(image);
	ARG_UNUSED(slot);
	ARG_UNUSED(what);
	return -ENOSYS;
#endif
}

int boot_ram_start(const void *image, size_t len)
{
	return start(image, len, BOOT_TARGET_NONE, false);
}

int boot_ram_start_jbm(const void *image, size_t len)
{
	return start(image, len, BOOT_TARGET_NONE, true);
}

int boot_ram_run(const void *image, size_t len)
{
	bool jbm;
	int rc = boot_image_where(image, len, &jbm);

	if (rc != 0)
		return rc;
	return start(image, len, BOOT_TARGET_NONE, jbm);
}

/*
 * The handoff's two words as this program finds them, the first cleared: in the SRAM, or, on a
 * simulator, in the devicetree's boot_handoff, a zephyr,retention area of their size. 0, -ENOTSUP
 * on a board with neither, or the retained memory's error
 */
static int handoff_take(uint32_t words[2])
{
#if defined(START_FROM_RAM)
	words[0] = HANDOFF[0];
	words[1] = HANDOFF[1];
	HANDOFF[0] = 0;
	return 0;
#elif DT_NODE_HAS_STATUS_OKAY(DT_NODELABEL(boot_handoff))
	const struct device *dev = DEVICE_DT_GET(DT_NODELABEL(boot_handoff));
	const uint32_t none = 0;
	int rc;

	BUILD_ASSERT(DT_REG_SIZE(DT_NODELABEL(boot_handoff)) == 2 * sizeof(uint32_t),
		     "the handoff is two words");
	if (!device_is_ready(dev))
		return -ENODEV;
	rc = retention_read(dev, 0, (uint8_t *)words, 2 * sizeof(uint32_t));
	return rc != 0 ? rc : retention_write(dev, 0, (const uint8_t *)&none, sizeof(none));
#else
	ARG_UNUSED(words);
	return -ENOTSUP;
#endif
}

int boot_started_as(uint8_t *slot)
{
	uint32_t words[2];
	/* Once: a program started after this one some other way is no slot's */
	int rc = handoff_take(words);

	*slot = BOOT_TARGET_NONE;
	if (rc != 0)
		return rc;
	if (words[0] != HANDOFF_MAGIC)
		return -ENOENT;
	*slot = (uint8_t)words[1];
	return 0;
}

/*
 * A slot's program read and checked against what the record has of it: into the stage, where
 * there is one, JanusOS at its end, where it runs, a JBM at its start, which is copied
 * from there, and *image set to it; else a page at a time, as on mps2, which only checks it
 */
static int load(enum boot_target slot, const struct boot_rec_image *code, const uint8_t **image)
{
	static uint8_t page[DT_PROP(DT_GPARENT(DT_NODELABEL(code_a_partition)), write_block_size)];
	const struct flash_area *fa;
	size_t stage_size;
	uint8_t *stage = boot_stage(&stage_size);
	uint8_t *to = NULL;
	uint32_t crc = 0;
	int rc = 0;

	if (code->len < 8 || (stage_size > 0 && code->len > stage_size))
		return -EINVAL;
	if (stage_size > 0)
		to = is_jbm(slot) ? stage : stage + stage_size - code->len;
	rc = layout_open(slot, &fa);
	if (rc != 0)
		return rc;
	if (code->len > fa->fa_size) {
		rc = -EINVAL;
	} else if (to != NULL) {
		rc = flash_area_read(fa, 0, to, code->len);
		if (rc == 0)
			crc = crc32_ieee(to, code->len);
	} else {
		for (uint32_t off = 0; rc == 0 && off < code->len; off += sizeof(page)) {
			size_t n = MIN(sizeof(page), code->len - off);

			rc = flash_area_read(fa, off, page, n);
			crc = crc32_ieee_update(crc, page, n);
		}
	}
	flash_area_close(fa);
	if (rc != 0)
		return rc;
	*image = to;
	return crc == code->crc ? 0 : -EBADMSG;
}

int boot_trial_start(enum boot_target slot, const struct boot_rec_image *code)
{
	const bool b = slot == BOOT_TARGET_JANUS_B || slot == BOOT_TARGET_JBM_B;
	const char name = b ? 'B' : 'A';
	const char *what = is_jbm(slot) ? "jbm" : "janus";
	const uint8_t *image;
	int rc = load(slot, code, &image);

	if (rc != 0)
		return rc;
	LOG_INF("trial %s %c", what, name);
#if defined(CONFIG_SEMIHOST)
	report_handoff(is_jbm(slot));
#else
	return start(image, code->len, slot, is_jbm(slot));
#endif
}
