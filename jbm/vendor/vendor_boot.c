// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The boot loader's start from the NAND, see vendor_boot.h: sif_bbm_init()
 * (0x20027c90) and the bbm_det_bbm_blk() inlined in it, bbm_get_map_table() (0x20022270),
 * bbm_map_check() (0x20022898), bbm_init_table() (0x20022580), bbm_write_talbe() (0x200229a0),
 * bbm_get_page_num() (0x2002248c), bbm_get_phy_blk() (0x20022508), bbm_read_page()
 * (0x2002297c), port_read_page() (0x20027540), bbm_get_bb() (0x20022234, HAL_NAND_GET_BADBLK
 * 0x20030c0e), read_nand() (0x200275a4), and of dfu_flash_init() (0x200231e0) the ftab's reads,
 * the choice of the backup (0x20022e34) and the image's load (0x20023074). Each part mirrors
 * the boot loader's code statement for statement; the addresses are those of the code it
 * mirrors, and of each "b ." a vb_hang() stands for.
 *
 * How it differs from hal_sifli's sifli_bbm.c, which JanusOS runs:
 *  - its port_write_page() (0x2002759c) and port_erase_block() (0x2002753a) do nothing and
 *    succeed: the boot loader never changes the NAND. A table it makes, or brings up to the
 *    other copy's version, is in its RAM only, every start;
 *  - bbm_get_map_table() takes each copy's block by the version of the first page with the
 *    magic in each of its two blocks, then the latest page in the block taken whose header's
 *    CRC is right; a page that does not read is passed over in the first block, but stops the
 *    boot loader in the second and in the block taken;
 *  - the geometry is fixed: pages of 2048 bytes, 64 to a block.
 * The table's own CRC is never checked, by either.
 */
#include "vendor_boot.h"

#include <stdlib.h>
#include <string.h>

#define PAGE	      2048u
#define PAGES	      64u
#define BLOCK_SHIFT   17
#define BBM_MAGIC     0x5366424du
#define TABLE_SIZE    0x208u
#define TABLE_HCRC    0x10
#define TABLE_TCRC    0x14
#define TABLE_IDX_BIT 0x80000000u

/* The ftab, the SDK's struct sec_configuration (tools/gen_ftab.py) */
#define NAND_BASE    0x62000000u
#define SECF	     0x53454346u
#define CFG_LEN	     0x2c10u
#define CFG_PART(id) (4u + 16u * (id))
#define CFG_IMG(k)   (0x1000u + 0x200u * (k))
#define CFG_RUN_HCPU 0x2c08u
/* The most the PSRAM it loads into holds */
#define IMAGE_MAX (16u << 20)

static uint32_t le32(const uint8_t *p)
{
	return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24;
}

static uint16_t le16(const uint8_t *p)
{
	return (uint16_t)(p[0] | p[1] << 8);
}

static void put32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
	p[2] = (uint8_t)(v >> 16);
	p[3] = (uint8_t)(v >> 24);
}

static void put16(uint8_t *p, uint16_t v)
{
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
}

/* Its globals, at 0x20031b1c */
static uint8_t s_init_flag;
static uint32_t s_bkup, s_total, s_user;
/*
 * bbm_ctx, as u16 slots: the counts that index it are not checked, so a third copy found of a
 * table spills into the next array, as in the boot loader. [0..1] tblk1, [2..3] tblk2, [4..7]
 * idle_blk, [8..9] cur_blk
 */
static uint16_t s_ctx[12];
#define TBLK1(i)  s_ctx[0 + (i)]
#define TBLK2(i)  s_ctx[2 + (i)]
#define IDLE(i)	  s_ctx[4 + (i)]
#define CURBLK(i) s_ctx[8 + (i)]
/* bbm_page_cache, at 0x20034764, and bbm_local[2], at 0x20034fe4 */
static uint8_t s_cache[0x880];
static uint8_t s_local[2 * TABLE_SIZE];
#define LOCAL(t) (&s_local[(t) * TABLE_SIZE])

/* bbm_crc_check(), 0x2002220c: zlib's CRC-32 (its table at 0x20028958) */
static uint32_t crc32(const uint8_t *buf, uint32_t size)
{
	uint32_t crc = 0xffffffffu;

	while (size--) {
		crc ^= *buf++;
		for (int k = 0; k < 8; k++)
			crc = crc & 1 ? crc >> 1 ^ 0xedb88320u : crc >> 1;
	}
	return ~crc;
}

/*
 * HAL_NAND_READ_WITHOOB, 0x20030ce4: size + spare_len, or 0, the buffers then left as they
 * were (0x20030d62)
 */
static int hal_read(int blk, int page, uint32_t off, uint8_t *buff, uint32_t size, uint8_t *spare,
		    uint32_t spare_len)
{
	uint8_t d[PAGE], s[128];

	if (off + size > PAGE || spare_len > 128)
		return 0;
	if (vb_read_page(blk, page, d, s, (int)spare_len) == 0)
		return 0;
	if (buff && size)
		memcpy(buff, d + off, size);
	if (spare && spare_len)
		memcpy(spare, s, spare_len);
	return (int)(size + spare_len);
}

static int port_read_page(int blk, int page, int offset, uint8_t *buff, uint32_t size)
{
	if ((uint32_t)offset + size > PAGE)
		vb_hang(0x2002754e, "port_read_page past the page");
	return hal_read(blk, page, (uint32_t)offset, buff, size, NULL, 0);
}

/* Bad if the 4 spare bytes of page 0 do not read, or the first is not 0xff (0x20030c16) */
static int bbm_get_bb(int blk)
{
	uint8_t oob[4] = { 0 };

	return hal_read(blk, 0, 0, NULL, 0, oob, 4) == 0 || oob[0] != 0xff;
}

static int bbm_map_check(const uint8_t *t)
{
	int n = (int)s_bkup - 4;

	if (le32(t) != BBM_MAGIC)
		return 1;
	for (int i = 0; i < n; i++) {
		uint16_t l = le16(t + VB_TABLE_MAP + 4 * i), p = le16(t + VB_TABLE_MAP + 4 * i + 2);

		if (l == 0) {
			if (p == 0)
				return 0;
			vb_hang(0x20022920, "Map error0: logic 0, phy not");
		}
		if (p == 0)
			vb_hang(0x20022920, "Map error0: phy 0, logic not");
		if (l >= s_user || p < s_user)
			vb_hang(0x2002292c, "Map error: logic or phy out of range");
		for (int j = i + 1; j < n; j++) {
			uint16_t pj = le16(t + VB_TABLE_MAP + 4 * j + 2);

			if (pj == 0)
				break;
			if (pj == p)
				vb_hang(0x2002290a, "2 logic blocks map to same blk");
		}
	}
	return 0;
}

/* The first page whose first word is 0xffffffff, or -1 */
static int bbm_get_page_num(int blk)
{
	for (uint32_t page = 0; page < PAGES; page++) {
		if (port_read_page(blk, (int)page, 0, s_cache, PAGE) != 0 &&
		    le32(s_cache) == 0xffffffffu)
			return (int)page;
	}
	return -1;
}

/* Its reads and its check of the map, but its write does nothing */
static int bbm_write_talbe(int tid, uint16_t blk)
{
	int page = bbm_get_page_num(blk);

	if ((uint32_t)page > PAGES - 1)
		return page;
	memset(s_cache + TABLE_SIZE, 0xff, PAGE - TABLE_SIZE);
	memcpy(s_cache, LOCAL(tid), TABLE_SIZE);
	return bbm_map_check(s_cache);
}

/* Copy tid of the table into bbm_local[tid]: its version, or 0 for none taken */
static uint32_t bbm_get_map_table(int tid)
{
	uint16_t b1 = tid ? TBLK2(0) : TBLK1(0), b2 = tid ? TBLK2(1) : TBLK1(1), blk;
	uint32_t v1 = 0, v2 = 0, best = 0;

	/* 0x200222b4: the version of b1's first page with the magic, its CRC not checked */
	for (uint32_t page = 0; b1 && page < PAGES; page++) {
		if (port_read_page(b1, (int)page, 0, s_cache, PAGE) == 0)
			continue;
		if (le32(s_cache) == BBM_MAGIC) {
			v1 = le32(s_cache + VB_TABLE_VERSION) & ~TABLE_IDX_BIT;
			break;
		}
	}
	/* 0x200222f2: the same of b2, but a page that does not read stops it */
	for (uint32_t page = 0; b2 && page < PAGES; page++) {
		if (port_read_page(b2, (int)page, 0, s_cache, PAGE) < 1)
			vb_hang(0x200223f6, "Read bbm v1 page fail");
		if (le32(s_cache) == BBM_MAGIC) {
			v2 = le32(s_cache + VB_TABLE_VERSION) & ~TABLE_IDX_BIT;
			break;
		}
	}
	if (v1 == v2)
		return 0;
	blk = v1 > v2 ? b1 : b2;
	CURBLK(tid) = blk;
	/*
	 * 0x2002237a: of the block taken, the latest version whose header's CRC is right, up to
	 * the first page not written; a page that does not read stops it
	 */
	for (uint32_t page = 0; page < PAGES; page++) {
		uint32_t m, ver;

		if (port_read_page(blk, (int)page, 0, s_cache, PAGE) < 1)
			vb_hang(0x20022402, "Read bbm v2 page fail");
		m = le32(s_cache);
		if (m == 0xffffffffu)
			break;
		if (m != BBM_MAGIC)
			continue;
		ver = le32(s_cache + VB_TABLE_VERSION) & ~TABLE_IDX_BIT;
		if (ver > best && crc32(s_cache, 16) == le32(s_cache + TABLE_HCRC)) {
			memcpy(LOCAL(tid), s_cache, TABLE_SIZE);
			best = ver;
		}
	}
	return best;
}

/* A chip with no table: one made in RAM, of the blocks bad from the factory */
static void bbm_init_table(void)
{
	uint8_t *t0 = LOCAL(0);
	uint32_t cnt = 0, blk;
	int n = 0;

	if (le32(t0) == BBM_MAGIC || le32(LOCAL(1)) == BBM_MAGIC)
		vb_hang(0x200225fc, "Initial table fail");
	put16(t0 + VB_TABLE_BAD, 0);
	put32(t0, BBM_MAGIC);
	put32(t0 + VB_TABLE_VERSION, 1);
	put16(t0 + VB_TABLE_FREE, (uint16_t)(s_bkup - 4));
	put16(t0 + VB_TABLE_NEXT, (uint16_t)(s_total - 1));
	put16(t0 + 0x0e, (uint16_t)s_user);
	/* 0x200225ba: the spare area "erased", which only counts its bad blocks out */
	for (uint32_t i = s_user; i < s_total; i++) {
		if (bbm_get_bb((int)i))
			put16(t0 + VB_TABLE_FREE, (uint16_t)(le16(t0 + VB_TABLE_FREE) - 1));
	}
	/* 0x20022610: each bad block of the rest at the last good spare block left */
	for (uint32_t i = 0; i < s_user; i++) {
		int bad;

		if (!bbm_get_bb((int)i))
			continue;
		do {
			bad = bbm_get_bb(le16(t0 + VB_TABLE_NEXT));
			put16(t0 + VB_TABLE_NEXT, (uint16_t)(le16(t0 + VB_TABLE_NEXT) - 1));
			put16(t0 + VB_TABLE_FREE, (uint16_t)(le16(t0 + VB_TABLE_FREE) - 1));
		} while (bad && le16(t0 + VB_TABLE_FREE) != 0);
		if (!bad) {
			uint32_t o = VB_TABLE_MAP + 4 * cnt;

			if (o + 4 > sizeof(s_local))
				vb_hang(0xffffffff, "a map past bbm_local");
			put16(s_local + o, (uint16_t)i);
			put16(s_local + o + 2, (uint16_t)(le16(t0 + VB_TABLE_NEXT) + 1));
		}
		cnt++;
		put16(t0 + VB_TABLE_BAD, (uint16_t)(le16(t0 + VB_TABLE_BAD) + 1));
	}
	if (le16(t0 + VB_TABLE_FREE) == 0)
		vb_hang(0x2002276e, "No backup block any more");
	put32(t0 + TABLE_HCRC, crc32(t0, 16));
	put32(t0 + TABLE_TCRC, crc32(t0 + VB_TABLE_MAP, s_bkup * 4 - 16));
	memcpy(LOCAL(1), t0, TABLE_SIZE);
	put32(LOCAL(1) + VB_TABLE_VERSION, le32(LOCAL(1) + VB_TABLE_VERSION) | TABLE_IDX_BIT);
	put32(LOCAL(1) + TABLE_HCRC, crc32(LOCAL(1), 16));
	/*
	 * 0x200226e0: four good spare blocks whose page 0 reads, its first word 0xffffffff: the
	 * erase above having done nothing, a block that holds anything is not one
	 */
	for (blk = s_user; blk < s_total && n < 4; blk++) {
		if (bbm_get_bb((int)blk))
			continue;
		memset(s_cache, 0xff, PAGE);
		if (port_read_page((int)blk, 0, 0, s_cache, PAGE) == (int)PAGE &&
		    le32(s_cache) == 0xffffffffu)
			IDLE(n++) = (uint16_t)blk;
	}
	if (n < 4)
		vb_hang(0x20022766, "empty table not enough for initial");
	bbm_write_talbe(0, IDLE(0));
	CURBLK(0) = TBLK1(0) = IDLE(0);
	IDLE(0) = 0;
	bbm_write_talbe(1, IDLE(1));
	CURBLK(1) = TBLK2(0) = IDLE(1);
	IDLE(1) = 0;
	TBLK1(1) = IDLE(2);
	TBLK2(1) = IDLE(3);
}

static void sif_bbm_init(uint32_t total_size)
{
	int tab1 = 0, tab2 = 0, idle = 0, sta = -1;
	uint32_t blk;

	if (s_init_flag == 1)
		return;
	s_init_flag = 1;
	s_bkup = total_size >> 22;
	s_total = total_size >> BLOCK_SHIFT;
	s_user = s_total - s_bkup;
	memset(s_ctx, 0, sizeof(s_ctx));
	memset(s_local, 0, sizeof(s_local));

	/*
	 * bbm_det_bbm_blk(), 0x20027ce2: the spare area's good blocks whose page 0 reads, by
	 * page 0 only: a copy of the table, 1 or 2 by the index bit of its version, or idle,
	 * erased or not; up to the fourth of them
	 */
	for (blk = s_user; blk < s_total; blk++) {
		if (bbm_get_bb((int)blk))
			continue;
		memset(s_cache, 0xff, PAGE);
		if (port_read_page((int)blk, 0, 0, s_cache, PAGE) != (int)PAGE)
			continue;
		if (le32(s_cache) != BBM_MAGIC)
			IDLE(idle++) = (uint16_t)blk;
		else if (le32(s_cache + VB_TABLE_VERSION) & TABLE_IDX_BIT)
			s_ctx[2 + tab2++] = (uint16_t)blk;
		else
			s_ctx[0 + tab1++] = (uint16_t)blk;
		if (tab1 + tab2 + idle < 4)
			continue;
		if (tab2 == 0 || tab1 == 0) {
			sta = 1;
		} else if (tab2 >= 2 && tab1 >= 2) {
			sta = 0;
		} else {
			uint16_t ib = IDLE(0);

			if (TBLK1(0) == 0) {
				TBLK1(0) = ib;
				ib = IDLE(1);
			} else if (TBLK1(1) == 0) {
				TBLK1(1) = ib;
				ib = IDLE(1);
			} else if (ib == 0) {
				ib = IDLE(1);
			}
			if (TBLK2(0) == 0)
				TBLK2(0) = ib;
			else if (TBLK2(1) == 0)
				TBLK2(1) = ib;
			sta = 2;
		}
		break;
	}

	if (sta == 0 || sta == 2) {
		int v1 = (int)bbm_get_map_table(0), v2 = (int)bbm_get_map_table(1);

		/* The older copy brought up to the newer, in RAM only */
		if (v1 > v2) {
			memcpy(LOCAL(1), LOCAL(0), TABLE_SIZE);
			put32(LOCAL(1) + VB_TABLE_VERSION,
			      le32(LOCAL(1) + VB_TABLE_VERSION) | TABLE_IDX_BIT);
			put32(LOCAL(1) + TABLE_HCRC, crc32(LOCAL(1), 16));
			bbm_write_talbe(1, CURBLK(1));
		} else if (v1 < v2) {
			memcpy(LOCAL(0), LOCAL(1), TABLE_SIZE);
			put32(LOCAL(0) + VB_TABLE_VERSION,
			      le32(LOCAL(0) + VB_TABLE_VERSION) & ~TABLE_IDX_BIT);
			put32(LOCAL(0) + TABLE_HCRC, crc32(LOCAL(0), 16));
			bbm_write_talbe(0, CURBLK(0));
		}
		if (bbm_map_check(LOCAL(0)) != 0)
			vb_hang(0x20027ea2, "Check bbm table fail");
	} else if (sta == 1) {
		bbm_init_table();
	} else {
		vb_hang(0x20027e60, "detect result not reasonable");
	}
}

static int bbm_get_phy_blk(uint16_t log_blk)
{
	if (log_blk >= s_user)
		return -1;
	if (log_blk == 0)
		return 0;
	for (int i = 0; i < (int)s_bkup - 4; i++) {
		uint16_t l = le16(LOCAL(0) + VB_TABLE_MAP + 4 * i);
		uint16_t p = le16(LOCAL(0) + VB_TABLE_MAP + 4 * i + 2);

		if (l == log_blk) {
			if (p < s_user)
				vb_hang(0x2002254e, "Get map block error");
			return p;
		}
		if (l == 0 && p == 0)
			break;
	}
	return log_blk;
}

/* read_nand(): the bytes read, up to the first page that does not read whole */
static uint32_t read_nand(uint32_t addr, uint8_t *buf, uint32_t size)
{
	uint32_t off = addr >= NAND_BASE ? addr - NAND_BASE : addr, cnt = 0;

	while (size) {
		uint32_t fill = size >= PAGE ? PAGE : size;
		int nblk = bbm_get_phy_blk((uint16_t)(off >> BLOCK_SHIFT));

		if (nblk < 0 || port_read_page(nblk, (int)(off >> 11 & 0x3f), (int)(off & 0x7ff),
					       buf + cnt, fill) != (int)fill)
			break;
		off += fill;
		size -= fill;
		cnt += fill;
	}
	return cnt;
}

/* The boot loader's table of chips, at 0x20028e8c: ID, as READ ID gives it, and size */
static const struct {
	uint8_t id[3];
	uint32_t size;
} s_chips[] = {
	{ { 0xc8, 0xa1, 0x48 }, 0x08000000 }, { { 0xc8, 0xb1, 0x48 }, 0x08000000 },
	{ { 0xc8, 0xd9, 0xc8 }, 0x08000000 }, { { 0xc9, 0x81, 0x00 }, 0x08000000 },
	{ { 0x81, 0xc9, 0x81 }, 0x08000000 }, { { 0x5e, 0x44, 0x5e }, 0x20000000 },
	{ { 0x01, 0x81, 0xc9 }, 0x08000000 }, { { 0x01, 0xc9, 0x81 }, 0x08000000 },
	{ { 0x0b, 0x31, 0x00 }, 0x08000000 }, { { 0x3c, 0xd2, 0xd2 }, 0x10000000 },
	{ { 0xe5, 0x21, 0xe5 }, 0x08000000 }, { { 0xcd, 0x60, 0x60 }, 0x04000000 },
	{ { 0xcd, 0x72, 0x72 }, 0x10000000 }, { { 0xcd, 0x71, 0x71 }, 0x08000000 },
	{ { 0xe5, 0xa5, 0xe5 }, 0x04000000 }, { { 0xe5, 0xf5, 0xe5 }, 0x04000000 },
	{ { 0xe5, 0xf1, 0xe5 }, 0x08000000 }, { { 0xe5, 0xa1, 0xe5 }, 0x08000000 },
	{ { 0x0b, 0x51, 0x00 }, 0x08000000 }, { { 0x3c, 0xd1, 0x3c }, 0x08000000 },
	{ { 0x3c, 0xd1, 0xd1 }, 0x08000000 }, { { 0xa1, 0xa5, 0x7f }, 0x08000000 },
	{ { 0xc9, 0x21, 0xc9 }, 0x08000000 }, { { 0x5e, 0xa2, 0xa1 }, 0x10000000 },
	{ { 0x5e, 0xa1, 0xa1 }, 0x08000000 }, { { 0xc8, 0x81, 0xc8 }, 0x08000000 },
	{ { 0xc8, 0x91, 0xc8 }, 0x08000000 }, { { 0xc8, 0x92, 0xc8 }, 0x10000000 },
	{ { 0xc8, 0x95, 0xc8 }, 0x20000000 },
};

uint32_t vb_nand_size(const uint8_t id[3])
{
	uint32_t size = 0;

	/* The last that matches */
	for (size_t i = 0; id[0] != 0 && id[0] != 0xff && i < sizeof(s_chips) / sizeof(s_chips[0]);
	     i++) {
		if (!memcmp(s_chips[i].id, id, 3))
			size = s_chips[i].size;
	}
	return size;
}

void vb_bbm_start(uint32_t size)
{
	s_init_flag = 0;
	sif_bbm_init(size);
}

int vb_phys_block(uint16_t blk)
{
	return bbm_get_phy_blk(blk);
}

uint32_t vb_read(uint32_t addr, uint8_t *buf, uint32_t size)
{
	return read_nand(addr, buf, size);
}

const uint8_t *vb_table(uint16_t blocks[2])
{
	blocks[0] = CURBLK(0);
	blocks[1] = CURBLK(1);
	return LOCAL(0);
}

enum vb_outcome vb_boot(uint32_t size, struct vb_boot *o)
{
	static uint8_t a[CFG_LEN], b[CFG_LEN], state[8];
	uint32_t p, id;
	int k;

	memset(o, 0, sizeof(*o));
	s_init_flag = 0;
	sif_bbm_init(size);

	/* 0x2002339e: five tries, a second apart, of which only the magic at 0x0 is checked */
	for (k = 5; k; k--) {
		read_nand(NAND_BASE, a, CFG_LEN);
		read_nand(NAND_BASE + 0x20000, b, CFG_LEN);
		read_nand(NAND_BASE + 0x23000, state, 8);
		if (le32(a) == SECF)
			break;
	}
	if (!k)
		return o->outcome = VB_NO_FTAB;
	/*
	 * 0x20022e34: the backup if its magic and its state's are right; the state's target unread
	 */
	if (le32(b) == SECF && le32(state) == SECF) {
		memcpy(a, b, CFG_LEN);
		o->by_backup = 1;
	}
	p = le32(a + CFG_RUN_HCPU);
	if (p == 0xffffffffu)
		vb_hang(0x20023510, "running_imgs[HCPU] not set");
	id = 2 + ((p - NAND_BASE - 0x1000u) >> 9);
	o->part = id;
	if (id - 2 >= 14)
		vb_hang(0x20023510, "image id past the table");
	if (le16(a + CFG_IMG(id - 2) + 6) & 1)
		return o->outcome = VB_ENCRYPTED;
	if ((int32_t)id > 9)
		vb_hang(0x20023510, "image id past 9");
	o->base = le32(a + CFG_PART(id));
	o->xip = le32(a + CFG_PART(id) + 8);
	o->length = le32(a + CFG_IMG(id - 2));
	/* 0x20023184: only the code slots' images, 3, 4, 7 and 8 */
	if ((uint32_t)((((int32_t)id - 2) & 3) - 1) > 1)
		vb_hang(0x20023510, "image id not 3, 4, 7 or 8");
	if (o->base != o->xip) {
		if (o->length > IMAGE_MAX)
			vb_hang(0xffffffff, "an image larger than the PSRAM");
		o->image = malloc(o->length ? o->length : 1);
		if (o->image == NULL)
			vb_hang(0xffffffff, "an image larger than the PSRAM");
		/* How much was read is not looked at */
		o->loaded = read_nand(o->base, o->image, o->length);
	}
	return o->outcome = VB_STARTS;
}
