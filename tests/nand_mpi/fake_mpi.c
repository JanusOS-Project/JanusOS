// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The fake MPI2 and its fake SPI NAND, see fake_mpi.h.
 */
#include "fake_mpi.h"

#include <zephyr/devicetree.h>
#include <zephyr/sys/crc.h>
#include <zephyr/sys/util.h>

#include <cmsis_core.h>
#include <cmsis/sf32lb52x/mpi.h>

#include <string.h>

#include "nand_sf32lb_mpi.h"

#define MPI_NODE DT_NODELABEL(test_mpi)
#define BASE	 DT_REG_ADDR_BY_NAME(MPI_NODE, ctrl)
#define WINDOW	 (DT_REG_ADDR_BY_NAME(MPI_NODE, nor) + SBUS_OFFSET)

#define REG_PROTECT 0xa0U
#define REG_MODE    0xb0U
#define REG_STATUS  0xc0U
#define OTP_EN	    0x40U
#define SPARE	    128U
/* Polls of its status a page read, a program or an erase stays busy for */
#define BUSY_POLLS 3U
/* What of a page the fake keeps: the largest page, of the blocks in use */
#define KEEP	   2048U
#define PAGES_KEEP 256U
/* The registers' last offset */
#define REGS (sizeof(MPI_TypeDef) / 4U)

struct kept {
	uint32_t row;
	bool used;
	uint8_t data[KEEP];
};

static struct fake_chip s_chip;
static struct fake_log s_log;
static uint32_t s_regs[REGS];
static uint32_t s_hrccr, s_hcmdr;
static struct fake_dwt s_dwt;
/* The chip's own: its registers, its cache, WRITE ENABLE, polls left busy; the pages written */
static uint8_t s_protect, s_mode, s_status;
static uint8_t s_cache[WINDOW_SIZE];
static bool s_wel, s_stuck;
static unsigned int s_busy;
static struct kept s_pages[PAGES_KEEP];
/* MPI2's FIFO, what of it a load has yet to take; and whether its command is done */
static uint8_t s_fifo[FIFO_SIZE];
static size_t s_in;
static bool s_done;

static void trace(uint8_t kind, uint32_t off, uint32_t value)
{
	uint8_t b[9] = { kind };

	memcpy(&b[1], &off, 4);
	memcpy(&b[5], &value, 4);
	s_log.trace = crc32_ieee_update(s_log.trace, b, sizeof(b));
	s_log.accesses++;
}

void fake_log_clear(void)
{
	s_log = (struct fake_log){ .block_min = UINT32_MAX };
}

void fake_start(const struct fake_chip *c)
{
	s_chip = *c;
	fake_log_clear();
	memset(s_regs, 0, sizeof(s_regs));
	/* The window as the boot loader set it, the chip's own quad read */
	s_hrccr = CCR(1, 1, 1, 8, 3, false);
	s_hcmdr = 0x6bU;
	s_regs[MPI_HRCCR / 4] = s_hrccr;
	s_regs[MPI_HCMDR / 4] = s_hcmdr;
	s_protect = c->protect;
	s_mode = c->mode;
	s_status = 0;
	memset(s_cache, 0xff, sizeof(s_cache));
	memset(s_pages, 0, sizeof(s_pages));
	s_wel = false;
	s_stuck = c->busy;
	s_busy = 0;
	s_in = 0;
	s_done = false;
}

const struct fake_log *fake_log(void)
{
	return &s_log;
}

uint8_t fake_feature(uint8_t reg)
{
	return reg == REG_PROTECT ? s_protect : reg == REG_MODE ? s_mode : s_status;
}

bool fake_window_kept(void)
{
	return s_regs[MPI_HRCCR / 4] == s_hrccr && s_regs[MPI_HCMDR / 4] == s_hcmdr;
}

static struct kept *kept(uint32_t row, bool make)
{
	struct kept *free = NULL;

	for (size_t i = 0; i < ARRAY_SIZE(s_pages); i++) {
		if (s_pages[i].used && s_pages[i].row == row)
			return &s_pages[i];
		if (!s_pages[i].used && free == NULL)
			free = &s_pages[i];
	}
	if (!make || free == NULL)
		return NULL;
	free->used = true;
	free->row = row;
	memset(free->data, 0xff, sizeof(free->data));
	return free;
}

const uint8_t *fake_page(uint32_t block, uint32_t page)
{
	const struct kept *k = kept(block * s_chip.pages_per_block + page, false);

	return k != NULL ? k->data : NULL;
}

/* ONFI's CRC-16 */
static uint16_t onfi_crc(const uint8_t *p, size_t len)
{
	uint16_t crc = 0x4f4e;

	while (len--) {
		crc ^= (uint16_t)(*p++ << 8);
		for (int i = 0; i < 8; i++)
			crc = (uint16_t)((crc << 1) ^ ((crc & 0x8000) ? 0x8005 : 0));
	}
	return crc;
}

/* The chip's parameter page into its cache, three copies */
static void onfi_page(void)
{
	uint8_t p[256] = { 'O', 'N', 'F', 'I' };
	uint16_t crc;

	memcpy(&p[80], &s_chip.page_size, 4);
	p[84] = SPARE;
	memcpy(&p[92], &s_chip.pages_per_block, 4);
	memcpy(&p[96], &s_chip.blocks, 4);
	p[100] = 1;
	crc = onfi_crc(p, 254);
	p[254] = (uint8_t)crc;
	p[255] = (uint8_t)(crc >> 8);
	if (s_chip.bad_crc)
		p[90] ^= 1;
	for (size_t i = 0; i < 3; i++)
		memcpy(&s_cache[i * sizeof(p)], p, sizeof(p));
}

static void page_read(uint32_t row)
{
	const struct kept *k;

	memset(s_cache, 0xff, sizeof(s_cache));
	s_busy = BUSY_POLLS;
	s_status &= ~0xf0U;
	if ((s_mode & OTP_EN) != 0U) {
		if (row != 1U)
			s_log.otp_wrong++;
		s_log.otp_reads++;
		if (!s_chip.no_page)
			onfi_page();
		if (s_chip.busy_after_page)
			s_stuck = true;
		return;
	}
	k = kept(row, false);
	if (k != NULL)
		memcpy(s_cache, k->data, sizeof(k->data));
}

/* A change of a row: whether the chip takes it, and s_status says how it went */
static bool change(uint32_t row, uint8_t fail)
{
	uint32_t block = row / s_chip.pages_per_block;
	bool ok = s_wel && s_protect == 0U && (s_mode & OTP_EN) == 0U;

	s_log.block_min = MIN(s_log.block_min, block);
	s_log.block_max = MAX(s_log.block_max, block);
	if ((s_mode & OTP_EN) != 0U)
		s_log.otp_wrong++;
	if (!ok)
		s_log.refused++;
	if (ok && s_chip.fail_change != 0U && --s_chip.fail_change == 0U)
		ok = false;
	s_status = ok ? s_status & ~fail : s_status | fail;
	s_wel = false;
	s_busy = BUSY_POLLS;
	return ok;
}

static void set_feature(uint8_t reg, uint8_t value)
{
	if (reg == REG_PROTECT) {
		s_protect = value;
	} else if (reg == REG_MODE) {
		if (s_chip.no_otp)
			value &= ~OTP_EN;
		if (s_chip.otp_until_reset || s_chip.otp_for_good)
			value |= s_mode & OTP_EN;
		s_mode = value;
	} else {
		s_log.unknown++;
	}
}

static uint8_t get_feature(uint8_t reg)
{
	if (reg != REG_STATUS)
		return fake_feature(reg);
	if (s_stuck)
		return s_status | STATUS_OIP;
	if (s_busy == 0U)
		return s_status;
	s_busy--;
	return s_status | STATUS_OIP;
}

/* The FIFO's bytes into the chip's cache from the command's column on */
static void load(bool rest_ff)
{
	uint32_t column = s_regs[MPI_AR1 / 4];
	size_t len = s_regs[MPI_DLR1 / 4] + 1U;

	if (rest_ff)
		memset(s_cache, 0xff, sizeof(s_cache));
	if (len != s_in || column + len > sizeof(s_cache) || !s_wel)
		s_log.unknown++;
	else
		memcpy(&s_cache[column], s_fifo, len);
	s_in = 0;
}

/* The command written to CMDR1, with the phases, the address and the length written before it */
static void command(uint8_t opcode)
{
	uint32_t ccr = s_regs[MPI_CCR1 / 4], addr = s_regs[MPI_AR1 / 4], want;
	struct kept *k;

	switch (opcode) {
	case CMD_RESET:
		want = CCR_RESET;
		s_protect = s_chip.protect;
		s_mode = s_chip.mode | (s_chip.otp_for_good ? s_mode & OTP_EN : 0U);
		s_status = 0;
		s_stuck = s_chip.busy;
		s_busy = BUSY_POLLS;
		break;
	case CMD_READ_ID:
		want = ccr;
		s_regs[MPI_DR / 4] = 0;
		if (!s_chip.id_after_address || ccr == CCR(1, 1, 0, 0, 1, false))
			memcpy(&s_regs[MPI_DR / 4], s_chip.id, sizeof(s_chip.id));
		else
			memset(&s_regs[MPI_DR / 4], 0xaa, sizeof(s_chip.id));
		break;
	case CMD_GET_FEATURE:
		want = CCR_GET_FEATURE;
		s_regs[MPI_DR / 4] = get_feature((uint8_t)addr);
		break;
	case CMD_SET_FEATURE:
		want = CCR_SET_FEATURE;
		set_feature((uint8_t)addr, (uint8_t)s_regs[MPI_DR / 4]);
		s_in = 0;
		break;
	case CMD_PAGE_READ:
		want = CCR_PAGE_READ;
		page_read(addr);
		break;
	case CMD_WRITE_ENABLE:
		want = CCR_WRITE_ENABLE;
		s_wel = true;
		break;
	case CMD_PROGRAM_LOAD:
	case CMD_PROGRAM_LOAD_RANDOM:
		want = CCR_PROGRAM_LOAD;
		s_log.quad++;
		load(opcode == CMD_PROGRAM_LOAD);
		break;
	case CMD_PROGRAM_LOAD_X1:
	case CMD_PROGRAM_LOAD_RANDOM_X1:
		want = CCR_PROGRAM_LOAD_X1;
		load(opcode == CMD_PROGRAM_LOAD_X1);
		break;
	case CMD_PROGRAM_EXECUTE:
		want = CCR_ROW;
		s_log.programs++;
		if (!change(addr, STATUS_P_FAIL))
			break;
		k = kept(addr, true);
		if (k == NULL)
			s_log.unknown++;
		for (size_t i = 0; k != NULL && i < sizeof(k->data); i++)
			k->data[i] &= s_cache[i];
		break;
	case CMD_BLOCK_ERASE:
		want = CCR_ROW;
		s_log.erases++;
		if (addr % s_chip.pages_per_block != 0U)
			s_log.unknown++;
		if (!change(addr, STATUS_E_FAIL))
			break;
		for (size_t i = 0; i < ARRAY_SIZE(s_pages); i++) {
			if (s_pages[i].row - addr < s_chip.pages_per_block)
				s_pages[i].used = false;
		}
		break;
	default:
		want = ~ccr;
		break;
	}
	if (ccr != want)
		s_log.unknown++;
}

uint32_t fake_read32(uintptr_t addr)
{
	uint32_t off = addr - BASE, value;

	if (off == MPI_SR)
		value = s_done && !s_chip.no_answer ? MPI_SR_TCF : 0U;
	else
		value = off / 4 < REGS ? s_regs[off / 4] : 0U;
	trace('r', off, value);
	return value;
}

void fake_write32(uint32_t value, uintptr_t addr)
{
	uint32_t off = addr - BASE;

	trace('w', off, value);
	if (off / 4 >= REGS) {
		s_log.unknown++;
		return;
	}
	s_regs[off / 4] = value;
	if (off == MPI_DR && s_in + 4 <= sizeof(s_fifo)) {
		memcpy(&s_fifo[s_in], &value, 4);
		s_in += 4;
	} else if (off == MPI_FIFOCR && (value & MPI_FIFOCR_TXCLR) != 0U) {
		s_in = 0;
	} else if (off == MPI_SCR && (value & MPI_SCR_TCFC) != 0U) {
		s_done = false;
	} else if (off == MPI_CMDR1) {
		s_done = true;
		if (!s_chip.no_answer)
			command((uint8_t)value);
	}
}

/* The window invalidated: what a read of it gives from now on is the chip's cache */
void fake_invalidate(void *addr, size_t size)
{
	uint32_t ccr = s_regs[MPI_HRCCR / 4];

	trace('i', (uint32_t)((uintptr_t)addr - WINDOW), (uint32_t)size);
	if (FIELD_GET(MPI_CCR1_DMODE_Msk, ccr) == 3U && !s_chip.quad)
		memset((void *)WINDOW, 0x5a, sizeof(s_cache));
	else
		memcpy((void *)WINDOW, s_cache, sizeof(s_cache));
}

void fake_busy_wait(uint32_t us)
{
	ARG_UNUSED(us);
}

struct fake_dwt *fake_dwt(void)
{
	/* 10 us of the waits' 240 MHz a look */
	s_dwt.CYCCNT += 2400U;
	return &s_dwt;
}
