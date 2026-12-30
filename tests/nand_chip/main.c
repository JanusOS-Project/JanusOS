// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The SPI NAND chips of hal_sifli's table as the MPI2 driver takes them
 * (drivers/nand/nand_sf32lb_chip.h): every row of the table found by its ID, of its list's type and
 * of the size the row has; the chips the driver knew before the table, as it drove them; a chip of
 * each other kind the table's flags make, its geometry; the chips the driver adds to the table; a
 * chip not in the table, read on one line, and its size from its ONFI parameter page; the ECC
 * status of each of the table's modes; the rows and columns of pages.
 */
#include "nand_sf32lb_chip.h"

#include <zephyr/kernel.h>
#include <zephyr/sys/util.h>

/* The table itself, to go through: hal_sifli's headers as drivers/nand/ has them */
#ifdef CONFIG_SOC_FAMILY_SF32
#include <bf0_hal.h>
#endif
#include <flash_table.h>

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The lists of the table, one a command type */
#define TYPES 6

static int s_failures;

#define CHECK(cond)                                                              \
	do {                                                                     \
		if (!(cond)) {                                                   \
			printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
			s_failures++;                                            \
		}                                                                \
	} while (0)

#define CHECK_EQ(a, b)                                                                            \
	do {                                                                                      \
		long long _a = (long long)(a), _b = (long long)(b);                               \
		if (_a != _b) {                                                                   \
			printf("  FAIL %s:%d: %s == %s (%lld != %lld)\n", __FILE__, __LINE__, #a, \
			       #b, _a, _b);                                                       \
			s_failures++;                                                             \
		}                                                                                 \
	} while (0)

static void run(const char *name, void (*fn)(void))
{
	int before = s_failures;

	fn();
	printf("%s: %s\n", name, s_failures == before ? "ok" : "FAILED");
}

/* The chip of an ID, which must be found */
static struct sf32lb_nand_chip found(uint8_t maker, uint8_t dev1, uint8_t dev2)
{
	const uint8_t id[3] = { maker, dev1, dev2 };
	struct sf32lb_nand_chip c = { 0 };

	CHECK_EQ(sf32lb_nand_chip_find(id, &c), 0);
	CHECK(memcmp(c.id, id, sizeof(id)) == 0);
	return c;
}

/* MPI2's phases of the cache read */
static void check_read(const struct sf32lb_nand_chip *c, uint8_t opcode, uint8_t addr_lines,
		       uint8_t dummy)
{
	CHECK_EQ(c->read.opcode, opcode);
	CHECK_EQ(c->read.ins_lines, 1);
	CHECK_EQ(c->read.addr_lines, addr_lines);
	/* The column, two bytes */
	CHECK_EQ(c->read.addr_size, 1);
	CHECK_EQ(c->read.dummy, dummy);
	CHECK_EQ(c->read.data_lines, 3);
}

static void test_every_row(void)
{
	unsigned int rows = 0;

	for (unsigned int t = 0; t < TYPES; t++) {
		for (FT_CONST FLASH_RDID_TYPE_T *r = nand_cmd_id_pool[t];
		     r->manufacture_id != FLASH_INVALID_ID; r++) {
			const uint8_t id[3] = { r->manufacture_id, r->memory_type,
						r->memory_density };
			struct sf32lb_nand_chip c;

			rows++;
			CHECK_EQ(sf32lb_nand_chip_find(id, &c), 0);
			/* Found in the list it is in: no ID is in two */
			CHECK_EQ(c.type, t);
			CHECK_EQ((uint64_t)c.blocks * c.pages_per_block * c.page_size, r->mem_size);
			CHECK(c.page_size == 2048 || c.page_size == 4096);
			CHECK(c.pages_per_block == 64 || c.pages_per_block == 128);
			CHECK(c.ecc <= SF32LB_NAND_ECC_2_T3);
			CHECK(c.spare_write == 64 || c.spare_write == 128);
			CHECK_EQ(c.spare_size, c.spare_write);
			CHECK_EQ(c.status_reg, 0xc0);
			CHECK_EQ(c.protect_reg, 0xa0);
			CHECK_EQ(c.mode_reg, 0xb0);
			/* The ECC on, on every chip */
			CHECK(c.mode_set & 0x10);
			CHECK(c.read.data_lines == 3);
		}
	}
	printf("  %u rows\n", rows);
	CHECK_EQ(rows, 58);
}

/* The three the driver knew before the table, as it drove them */
static void test_known_before(void)
{
	struct sf32lb_nand_chip c = found(0x3c, 0xd1, 0xd1);

	/* The HK10's HSESYHDSW1G, type 2: 1-1-4 with 8 dummy cycles, four lines set */
	CHECK_EQ(c.type, 2);
	check_read(&c, 0x6b, 1, 8);
	CHECK_EQ(c.mode_set, 0x11);
	CHECK_EQ(c.ecc, SF32LB_NAND_ECC_2_T1);
	CHECK_EQ(c.spare_write, 64);
	/* 2048+64 B pages: what the cache gives past them changes from one read to the next */
	CHECK_EQ(c.spare_size, 64);
	CHECK_EQ(c.page_size, 2048);
	CHECK_EQ(c.pages_per_block, 64);
	CHECK_EQ(c.blocks, 1024);
	CHECK(!c.plane_select);

	/* The GD5F1GM7RE and UE, type 5: 1-4-4 with 4, a status of 3 corrected */
	for (int i = 0; i < 2; i++) {
		c = found(0xc8, i == 0 ? 0x81 : 0x91, 0xc8);
		CHECK_EQ(c.type, 5);
		check_read(&c, 0xeb, 3, 4);
		CHECK_EQ(c.mode_set, 0x11);
		CHECK_EQ(c.ecc, SF32LB_NAND_ECC_2_T2);
		CHECK_EQ(c.spare_write, 128);
		CHECK_EQ(c.spare_size, 128);
		CHECK_EQ(c.blocks, 1024);
	}
}

/* A chip of each other kind the types and the flags make */
static void test_kinds(void)
{
	struct sf32lb_nand_chip c;

	/* W25N01GV, type 0: no four lines to set, reads from the cache set instead */
	c = found(0xef, 0xaa, 0x21);
	CHECK_EQ(c.type, 0);
	check_read(&c, 0xeb, 3, 4);
	CHECK_EQ(c.mode_set, 0x18);

	/* XT26G01D, type 1: 2 dummy cycles; ECC of 4 bits, the low two the result */
	c = found(0x0b, 0x31, 0x00);
	CHECK_EQ(c.type, 1);
	check_read(&c, 0xeb, 3, 2);
	CHECK_EQ(c.ecc, SF32LB_NAND_ECC_4_T1);

	/* The HSESDDDSW1G, the HK10's chip's ID but for its last byte, type 3: nothing to set */
	c = found(0x3c, 0xd1, 0x3c);
	CHECK_EQ(c.type, 3);
	check_read(&c, 0x6b, 1, 8);
	CHECK_EQ(c.mode_set, 0x10);

	/* FM25LS01, type 4 */
	c = found(0xa1, 0xa5, 0x7f);
	CHECK_EQ(c.type, 4);
	check_read(&c, 0xeb, 3, 4);
	CHECK_EQ(c.mode_set, 0x10);

	/* DS35M2GB, 2 Gbit, planes: the odd blocks' cache bit 12 up */
	c = found(0xe5, 0xa2, 0xe5);
	CHECK(c.plane_select);
	CHECK_EQ(c.ecc, SF32LB_NAND_ECC_3_T1);
	CHECK_EQ(c.blocks, 2048);

	/* XCSP4AAPK, 4 Gbit, blocks of 128 pages */
	c = found(0x8c, 0xb1, 0x8c);
	CHECK_EQ(c.page_size, 2048);
	CHECK_EQ(c.pages_per_block, 128);
	CHECK_EQ(c.blocks, 2048);
	CHECK(!c.plane_select);

	/* XT26G04D, 4 Gbit, pages of 4 KB */
	c = found(0x0b, 0x33, 0x00);
	CHECK_EQ(c.page_size, 4096);
	CHECK_EQ(c.pages_per_block, 64);
	CHECK_EQ(c.blocks, 2048);

	/* DS35M12B, 512 Mbit */
	c = found(0xe5, 0xa5, 0xe5);
	CHECK_EQ(c.blocks, 512);

	/* F35SQB004G, ECC of 3 bits, 7 the only failure */
	c = found(0xcd, 0x53, 0x53);
	CHECK_EQ(c.ecc, SF32LB_NAND_ECC_3_T2);
	CHECK_EQ(c.page_size, 4096);

	/* HYF1GQ4UTXCAE, ECC of 2 bits, 1 and 2 corrected */
	c = found(0x01, 0x15, 0x01);
	CHECK_EQ(c.ecc, SF32LB_NAND_ECC_2_T3);

	/* XT26G01C, ECC of 4 bits, the bits corrected */
	c = found(0x0b, 0x11, 0x00);
	CHECK_EQ(c.ecc, SF32LB_NAND_ECC_4_T2);
}

/* The original two the table lacks, of type 1 as in its own table: 1 Gbit, 2 KB pages */
static void test_added(void)
{
	const struct sf32lb_nand_chip xt = found(0x0b, 0x31, 0x00);
	struct sf32lb_nand_chip c;

	for (int i = 0; i < 2; i++) {
		c = found(0xc8, i == 0 ? 0xa1 : 0xb1, 0x48);
		CHECK_EQ(c.type, 1);
		check_read(&c, 0xeb, 3, 2);
		CHECK_EQ(c.mode_set, xt.mode_set);
		CHECK_EQ(c.page_size, 2048);
		CHECK_EQ(c.pages_per_block, 64);
		CHECK_EQ(c.blocks, 1024);
		CHECK(!c.plane_select);
	}
	/* Their third byte is the density: in another order, not them */
	CHECK_EQ(sf32lb_nand_chip_find((const uint8_t[]){ 0xc8, 0x48, 0xa1 }, &c), -ENOENT);
}

static void test_not_in_table(void)
{
	const uint8_t id[3] = { 0x12, 0x34, 0x56 };
	struct sf32lb_nand_chip c;

	CHECK_EQ(sf32lb_nand_chip_find(id, &c), -ENOENT);
	/* The HK10's chip with its bytes in another order is not it */
	CHECK_EQ(sf32lb_nand_chip_find((const uint8_t[]){ 0xd1, 0xd1, 0x3c }, &c), -ENOENT);

	sf32lb_nand_chip_generic(id, &c);
	CHECK(memcmp(c.id, id, sizeof(id)) == 0);
	CHECK_EQ(c.type, SF32LB_NAND_GENERIC);
	/* READ FROM CACHE on one line: the column, a dummy byte, the data */
	CHECK_EQ(c.read.opcode, 0x03);
	CHECK_EQ(c.read.ins_lines, 1);
	CHECK_EQ(c.read.addr_lines, 1);
	CHECK_EQ(c.read.addr_size, 1);
	CHECK_EQ(c.read.dummy, 8);
	CHECK_EQ(c.read.data_lines, 1);
	/* Nothing of the chip set, nothing written; its size not known, not guessed */
	CHECK_EQ(c.mode_set, 0);
	CHECK_EQ(c.spare_write, 0);
	CHECK_EQ(c.spare_size, 0);
	CHECK_EQ(c.page_size, 0);
	CHECK_EQ(c.pages_per_block, 0);
	CHECK_EQ(c.blocks, 0);
	CHECK(!c.plane_select);
	CHECK_EQ(c.ecc, SF32LB_NAND_ECC_2_T1);
}

/* ONFI's CRC-16, as the test computes it, checked against a value of its own below */
static uint16_t crc16(const uint8_t *p, size_t len)
{
	uint16_t crc = 0x4f4e;

	while (len--) {
		crc ^= (uint16_t)(*p++ << 8);
		for (int i = 0; i < 8; i++)
			crc = (uint16_t)((crc << 1) ^ ((crc & 0x8000) ? 0x8005 : 0));
	}
	return crc;
}

static void put32(uint8_t *p, uint32_t v)
{
	for (int i = 0; i < 4; i++)
		p[i] = (uint8_t)(v >> (8 * i));
}

/* A parameter page's copy: page, spare, pages a block, blocks, dies; its CRC made */
static void onfi_copy(uint8_t *p, uint32_t page, uint16_t spare, uint32_t ppb, uint32_t blocks,
		      uint8_t dies)
{
	memset(p, 0, 256);
	memcpy(p, "ONFI", 4);
	memcpy(&p[32], "TEST NAND   ", 12);
	put32(&p[80], page);
	p[84] = (uint8_t)spare;
	p[85] = (uint8_t)(spare >> 8);
	put32(&p[92], ppb);
	put32(&p[96], blocks);
	p[100] = dies;
	p[254] = (uint8_t)crc16(p, 254);
	p[255] = (uint8_t)(crc16(p, 254) >> 8);
}

/*
 * The parameter page of the HK10 Pro Max's HSESYHDSW1G, read on the watch with OTP_EN set: its
 * first 144 bytes, the rest 0 but its CRC
 */
/* clang-format off */
static const uint8_t s_hiksemi[256] = {
	0x4f, 0x4e, 0x46, 0x49, 0x00, 0x00, 0x00, 0x00,
	0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x48, 0x49, 0x4b, 0x53, 0x45, 0x4d, 0x49, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x48, 0x53, 0x45, 0x53,
	0x59, 0x48, 0x44, 0x53, 0x57, 0x31, 0x47, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x3c, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x08, 0x00, 0x00, 0x40, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x40, 0x00, 0x00, 0x00,
	0x00, 0x04, 0x00, 0x00, 0x01, 0x00, 0x01, 0x14,
	0x00, 0x05, 0x04, 0x01, 0x00, 0x00, 0x01, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
	0x08, 0x00, 0x00, 0x00, 0x00, 0x20, 0x03, 0x10,
	0x27, 0xc2, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00,
	[254] = 0x85, [255] = 0xb1,
};
/* clang-format on */

static void test_onfi(void)
{
	static uint8_t pp[3 * 256];
	struct sf32lb_nand_chip c;

	/* A chip's own: its CRC as this computes it, and the size the table has for it */
	sf32lb_nand_chip_generic((const uint8_t[]){ 0x3c, 0xd1, 0xd1 }, &c);
	CHECK_EQ(sf32lb_nand_chip_onfi(s_hiksemi, sizeof(s_hiksemi), &c), 0);
	CHECK_EQ(c.page_size, 2048);
	CHECK_EQ(c.spare_size, 64);
	CHECK_EQ(c.pages_per_block, 64);
	CHECK_EQ(c.blocks, 1024);
	CHECK_EQ(crc16(s_hiksemi, 254), 0xb185);

	/* The CRC as computed apart from the code under test, by the bit, in Python */
	onfi_copy(pp, 2048, 64, 64, 1024, 1);
	CHECK_EQ(pp[254] | (pp[255] << 8), 0x5bab);

	/* All three copies good: the first */
	onfi_copy(&pp[256], 2048, 64, 64, 1024, 1);
	onfi_copy(&pp[512], 2048, 64, 64, 1024, 1);
	sf32lb_nand_chip_generic((const uint8_t[]){ 0x12, 0x34, 0x56 }, &c);
	CHECK_EQ(sf32lb_nand_chip_onfi(pp, sizeof(pp), &c), 0);
	CHECK_EQ(c.page_size, 2048);
	CHECK_EQ(c.spare_size, 64);
	CHECK_EQ(c.pages_per_block, 64);
	CHECK_EQ(c.blocks, 1024);
	/* Still a chip only read, on one line */
	CHECK_EQ(c.type, SF32LB_NAND_GENERIC);
	CHECK_EQ(c.spare_write, 0);
	CHECK_EQ(c.read.opcode, 0x03);

	/* The first copy's bit flipped: the second, which says another size */
	pp[90] ^= 1;
	onfi_copy(&pp[256], 4096, 256, 128, 2048, 1);
	CHECK_EQ(sf32lb_nand_chip_onfi(pp, sizeof(pp), &c), 0);
	CHECK_EQ(c.page_size, 4096);
	CHECK_EQ(c.spare_size, 256);
	CHECK_EQ(c.pages_per_block, 128);
	CHECK_EQ(c.blocks, 2048);
	/* The third alone, or none */
	pp[256 + 3] = 'J';
	CHECK_EQ(sf32lb_nand_chip_onfi(pp, sizeof(pp), &c), 0);
	CHECK_EQ(c.page_size, 2048);
	pp[512 + 254] ^= 0x80;
	CHECK_EQ(sf32lb_nand_chip_onfi(pp, sizeof(pp), &c), -ENOENT);
	/* Only as many copies as read */
	onfi_copy(&pp[256], 2048, 64, 64, 1024, 1);
	CHECK_EQ(sf32lb_nand_chip_onfi(pp, 256 + 255, &c), -ENOENT);
	CHECK_EQ(sf32lb_nand_chip_onfi(pp, 512, &c), 0);

	/* Of a chip the driver cannot read as it reads one: nothing of it taken */
	c.page_size = 1;
	onfi_copy(pp, 2048, 64, 64, 1024, 2);
	CHECK_EQ(sf32lb_nand_chip_onfi(pp, 256, &c), -ENOTSUP);
	onfi_copy(pp, 2048, 64, 64, 2048, 1);
	pp[113] = 1;
	pp[254] = (uint8_t)crc16(pp, 254);
	pp[255] = (uint8_t)(crc16(pp, 254) >> 8);
	CHECK_EQ(sf32lb_nand_chip_onfi(pp, 256, &c), -ENOTSUP);
	onfi_copy(pp, 512, 16, 32, 1024, 1);
	CHECK_EQ(sf32lb_nand_chip_onfi(pp, 256, &c), -ENOTSUP);
	onfi_copy(pp, 4096, 257, 64, 1024, 1);
	CHECK_EQ(sf32lb_nand_chip_onfi(pp, 256, &c), -ENOTSUP);
	onfi_copy(pp, 2048, 0, 64, 1024, 1);
	CHECK_EQ(sf32lb_nand_chip_onfi(pp, 256, &c), -ENOTSUP);
	onfi_copy(pp, 2048, 64, 96, 1024, 1);
	CHECK_EQ(sf32lb_nand_chip_onfi(pp, 256, &c), -ENOTSUP);
	onfi_copy(pp, 2048, 64, 256, 65537, 1);
	CHECK_EQ(sf32lb_nand_chip_onfi(pp, 256, &c), -ENOTSUP);
	onfi_copy(pp, 2048, 64, 64, 0, 1);
	CHECK_EQ(sf32lb_nand_chip_onfi(pp, 256, &c), -ENOTSUP);
	onfi_copy(pp, 2048, 64, 16, 1024, 1);
	CHECK_EQ(sf32lb_nand_chip_onfi(pp, 256, &c), -ENOTSUP);
	onfi_copy(pp, 2048, 64, 512, 1024, 1);
	CHECK_EQ(sf32lb_nand_chip_onfi(pp, 256, &c), -ENOTSUP);
	CHECK_EQ(c.page_size, 1);

	/* As many rows as three bytes address, and no more */
	onfi_copy(pp, 2048, 64, 256, 65536, 1);
	CHECK_EQ(sf32lb_nand_chip_onfi(pp, 256, &c), 0);
	CHECK_EQ(c.blocks, 65536);
}

/* Each mode against each status value, from its bits 4 up, as HAL_NAND_CHECK_ECC() has them */
static void test_ecc(void)
{
	static const struct {
		enum sf32lb_nand_ecc ecc;
		int want[16];
	} modes[] = {
		{ SF32LB_NAND_ECC_2_T1, { 0, 1, -EBADMSG, -EBADMSG } },
		{ SF32LB_NAND_ECC_2_T2, { 0, 1, -EBADMSG, 1 } },
		{ SF32LB_NAND_ECC_3_T1, { 0, 1, -EBADMSG, 1, -EBADMSG, 1, -EBADMSG, -EBADMSG } },
		{ SF32LB_NAND_ECC_3_T2, { 0, 1, 1, 1, 1, 1, 1, -EBADMSG } },
		{ SF32LB_NAND_ECC_4_T1,
		  { 0, 4, -EBADMSG, 8, 0, 5, -EBADMSG, 8, 0, 6, -EBADMSG, 8, 0, 7, -EBADMSG, 8 } },
		{ SF32LB_NAND_ECC_4_T2,
		  { 0, 1, 2, 3, 4, 5, 6, 7, 8, -EBADMSG, -EBADMSG, -EBADMSG, -EBADMSG, -EBADMSG,
		    -EBADMSG, -EBADMSG } },
		{ SF32LB_NAND_ECC_2_T3, { 0, 2, 6, -EBADMSG } },
	};

	for (size_t m = 0; m < ARRAY_SIZE(modes); m++) {
		/* The bits each mode reads: 2, 3 or 4 */
		unsigned int n = modes[m].ecc == SF32LB_NAND_ECC_4_T1 ||
						 modes[m].ecc == SF32LB_NAND_ECC_4_T2 ?
					 16 :
				 modes[m].ecc == SF32LB_NAND_ECC_3_T1 ||
						 modes[m].ecc == SF32LB_NAND_ECC_3_T2 ?
					 8 :
					 4;

		for (unsigned int v = 0; v < n; v++) {
			/* The chip busy, written, failed bits beside it change nothing */
			uint8_t sta = (uint8_t)(v << 4) | 0x0f;

			if (sf32lb_nand_ecc_result(modes[m].ecc, sta) != modes[m].want[v]) {
				printf("  mode %u, status %u\n", (unsigned int)modes[m].ecc, v);
				CHECK_EQ(sf32lb_nand_ecc_result(modes[m].ecc, sta),
					 modes[m].want[v]);
			}
			/* Nor do the bits above the mode's */
			if (n < 16)
				CHECK_EQ(sf32lb_nand_ecc_result(modes[m].ecc,
								sta | (uint8_t)(n << 4)),
					 modes[m].want[v]);
		}
	}
}

static void test_rows_columns(void)
{
	struct sf32lb_nand_chip c = found(0x3c, 0xd1, 0xd1);

	CHECK_EQ(sf32lb_nand_row(&c, 0, 0), 0);
	CHECK_EQ(sf32lb_nand_row(&c, 3, 5), 3 * 64 + 5);
	CHECK_EQ(sf32lb_nand_column(&c, 3, 2048), 2048);

	c = found(0x8c, 0xb1, 0x8c);
	CHECK_EQ(sf32lb_nand_row(&c, 3, 5), 3 * 128 + 5);

	c = found(0xe5, 0xa2, 0xe5);
	CHECK_EQ(sf32lb_nand_column(&c, 2, 100), 100);
	CHECK_EQ(sf32lb_nand_column(&c, 3, 100), 0x1000 + 100);
	CHECK_EQ(sf32lb_nand_column(&c, 3, 2048), 0x1000 + 2048);
}

int main(void)
{
	run("every row", test_every_row);
	run("known before", test_known_before);
	run("kinds", test_kinds);
	run("added", test_added);
	run("not in the table", test_not_in_table);
	run("parameter page", test_onfi);
	run("ECC", test_ecc);
	run("rows and columns", test_rows_columns);
	printf("%d failure(s)\n", s_failures);
	exit(s_failures == 0 ? 0 : 1);
	return 0;
}
