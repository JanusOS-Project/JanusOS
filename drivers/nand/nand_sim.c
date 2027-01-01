// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The simulator's fake NAND: a raw NAND (janus/drivers/nand.h) the size and shape of the watch's,
 * kept in a file of the host (sim_nand_file.h), that keeps NAND's rules and breaks as NAND
 * does (janus/drivers/sim_nand.h).
 *
 * The rules: a page is written once between two erases of its block, and a second write is
 * refused, loudly, where the chip would leave the page garbage; an erase is of a whole block.
 * Breaking: blocks worn out fail their erases and writes; pages may read with bits wrong, which
 * the ECC corrects up to 8 in each 512 bytes; the power may be cut in the middle of a write or
 * an erase.
 *
 * The file's meta, which pages are written and what is odd, is kept here too, 10 KB for the
 * watch's chip, and each change to it written through at once, so that the file is the chip at
 * every moment, a power cut or a crash of the simulator included.
 *
 * The early operations (janus/drivers/nand_early.h) are the same code on the same file, from
 * PRE_KERNEL_1 on: the file is the host's from before the kernel starts, its meta read at the
 * first of them, and the device's start reads what they changed.
 *
 * It may play a chip the watch's driver does not know (enum sim_nand_chip, in the file), as that
 * driver drives it (nand_sf32lb_mpi.c, nand_sf32lb_early.c): only read, but for the one block
 * unlocked. The file and what breaks in it stay the watch's chip's: a chip of blocks twice as large
 * is the same pages, counted two blocks to one.
 */
#define DT_DRV_COMPAT janus_sim_nand

#include "janus/drivers/nand.h"
#include "janus/drivers/nand_early.h"
#include "janus/drivers/sim_nand.h"
#include "janus/drivers/sim_nand_file.h"
#include "nand_sim_store.h"

#include <zephyr/device.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/reboot.h>

#include <zephyr/arch/common/semihost.h>

/* Semihosting's exit, which Zephyr has no name for, and its reason for a run time error */
#define SYS_EXIT		 0x18
#define ADP_STOPPED_RUNTIMEERROR 0x20023

#include <errno.h>
#include <stddef.h>
#include <string.h>

LOG_MODULE_REGISTER(nand, CONFIG_JANUS_NAND_LOG_LEVEL);

BUILD_ASSERT(DT_NUM_INST_STATUS_OKAY(DT_DRV_COMPAT) <= 1, "one fake NAND only");

#define BLOCKS	      DT_INST_PROP(0, block_count)
#define SIM_MAX_PAGES (BLOCKS * SIM_NAND_PAGES_PER_BLOCK)
#define SIM_MAX_PAGE  SIM_NAND_PAGE_SIZE
#define SIM_MAX_SPARE SIM_NAND_SPARE_SIZE

/* The meta's head, struct sim_nand_meta's first SIM_NAND_HEAD_SIZE bytes */
struct sim_nand_head {
	char magic[16];
	uint32_t version;
	uint32_t page_size;
	uint32_t spare_size;
	uint32_t pages_per_block;
	uint32_t blocks;
	uint32_t odd_count;
	struct sim_nand_cut armed;
	uint8_t chip;
	uint8_t pad[3];
};

BUILD_ASSERT(sizeof(struct sim_nand_head) == SIM_NAND_HEAD_SIZE &&
		     offsetof(struct sim_nand_head, armed) ==
			     offsetof(struct sim_nand_meta, armed) &&
		     offsetof(struct sim_nand_head, chip) == offsetof(struct sim_nand_meta, chip),
	     "the head as the meta has it");

struct sim_nand_data {
	struct k_mutex lock;
	struct sim_nand_head head;
	/* Blocks worn out, and pages written, bit n of byte n / 8; and the odd pages */
	uint8_t worn[BLOCKS / 8];
	uint8_t written[SIM_MAX_PAGES / 8];
	struct sim_nand_odd odd[SIM_NAND_ODD_PAGES];
	uint32_t reads, writes, erases, broken_rules;
	struct sim_nand_cut cut;
	/* What sim_nand_count() counts, and how many so far */
	struct sim_nand_filter count;
	uint32_t counted;
	/* One page and its spare bytes, for what the callers do not hand over whole */
	uint8_t page[SIM_MAX_PAGE + SIM_MAX_SPARE];
};

static const struct sim_nand_geometry s_g = {
	.page_size = SIM_NAND_PAGE_SIZE,
	.spare_size = SIM_NAND_SPARE_SIZE,
	.pages_per_block = SIM_NAND_PAGES_PER_BLOCK,
	.blocks = BLOCKS,
};
#define PAGE_SIZE	(s_g.page_size)
#define SPARE_SIZE	(s_g.spare_size)
#define PAGES_PER_BLOCK (s_g.pages_per_block)
#define PAGES		((uint32_t)sim_nand_pages(&s_g))
#define ECC_STEP	(s_g.page_size / SIM_NAND_ECC_STEPS)
#define DATA_OFF	0ull
#define SPARE_OFF	sim_nand_spare_off(&s_g)
#define META_OFF	sim_nand_meta_off(&s_g)

/* The chips it plays, by enum sim_nand_chip, SIM_NAND_CHIP_NO_SIZE having no device */
static const struct nand_info s_infos[] = {
	[SIM_NAND_CHIP_KNOWN] = {
		.page_size = SIM_NAND_PAGE_SIZE,
		.spare_size = SIM_NAND_SPARE_SIZE,
		.pages_per_block = SIM_NAND_PAGES_PER_BLOCK,
		.blocks = BLOCKS,
		.ecc_bits = SIM_NAND_ECC_BITS,
		.ecc_step = SIM_NAND_ECC_STEP,
		/* The Pro Max's HSESYHDSW1G */
		.id = { 0x3c, 0xd1, 0xd1 },
	},
	[SIM_NAND_CHIP_UNLISTED] = {
		.page_size = SIM_NAND_PAGE_SIZE,
		.spare_size = SIM_NAND_SPARE_SIZE,
		.pages_per_block = SIM_NAND_PAGES_PER_BLOCK,
		.blocks = BLOCKS,
		.ecc_bits = SIM_NAND_ECC_BITS,
		.ecc_step = SIM_NAND_ECC_STEP,
		/* In no table */
		.id = { 0x12, 0x34, 0x56 },
		.read_only = true,
	},
	[SIM_NAND_CHIP_UNLISTED_LARGE] = {
		.page_size = SIM_NAND_PAGE_SIZE,
		.spare_size = SIM_NAND_SPARE_SIZE,
		.pages_per_block = 2 * SIM_NAND_PAGES_PER_BLOCK,
		.blocks = BLOCKS / 2,
		.ecc_bits = SIM_NAND_ECC_BITS,
		.ecc_step = SIM_NAND_ECC_STEP,
		.id = { 0x12, 0x34, 0x78 },
		.read_only = true,
	},
};
/* The one played, and of a chip only read the block unlocked (nand_unlock()) */
static const struct nand_info *s_info = &s_infos[SIM_NAND_CHIP_KNOWN];
static uint32_t s_unlocked = NAND_LOCKED;

static inline uint32_t page_no(uint32_t block, uint32_t page)
{
	return block * PAGES_PER_BLOCK + page;
}

static inline bool bit(const uint8_t *map, uint32_t n)
{
	return map[n / 8] & (1u << (n % 8));
}

static inline void set_bit(uint8_t *map, uint32_t n, bool on)
{
	if (on)
		map[n / 8] |= 1u << (n % 8);
	else
		map[n / 8] &= ~(1u << (n % 8));
}

/* The meta's bytes from p, len of them, into the file as they are here: of the head, worn,
 * written or odd */
static int sync(struct sim_nand_data *d, const void *p, size_t len)
{
	const uint8_t *b = p;
	uint64_t at;

	if (b >= d->worn && b < d->worn + sizeof(d->worn))
		at = sim_nand_worn_at(&s_g) + (b - d->worn);
	else if (b >= d->written && b < d->written + sizeof(d->written))
		at = sim_nand_written_at(&s_g) + (b - d->written);
	else if (b >= (const uint8_t *)d->odd && b < (const uint8_t *)(d->odd + SIM_NAND_ODD_PAGES))
		at = sim_nand_odd_at(&s_g) + (b - (const uint8_t *)d->odd);
	else
		at = b - (const uint8_t *)&d->head;
	return sim_nand_store_write(META_OFF + at, p, len);
}

/* The whole meta into the file */
static int sync_all(struct sim_nand_data *d)
{
	int rc = sync(d, &d->head, sizeof(d->head));

	if (rc == 0)
		rc = sync(d, d->worn, BLOCKS / 8);
	if (rc == 0)
		rc = sync(d, d->written, PAGES / 8);
	if (rc == 0)
		rc = sync(d, d->odd, sizeof(d->odd));
	return rc;
}

static struct sim_nand_odd *odd_of(struct sim_nand_data *d, uint32_t n)
{
	for (uint32_t i = 0; i < d->head.odd_count; i++) {
		if (d->odd[i].page == n)
			return &d->odd[i];
	}
	return NULL;
}

/* Page n's entry, a new one if it has none; NULL if there is no room */
static struct sim_nand_odd *odd_new(struct sim_nand_data *d, uint32_t n)
{
	struct sim_nand_odd *o = odd_of(d, n);

	if (o != NULL)
		return o;
	if (d->head.odd_count == SIM_NAND_ODD_PAGES)
		return NULL;
	o = &d->odd[d->head.odd_count++];
	memset(o, 0, sizeof(*o));
	o->page = n;
	return o;
}

/* Drop the odd pages from first to first + count; the table is written whole after */
static void odd_drop(struct sim_nand_data *d, uint32_t first, uint32_t count)
{
	uint32_t kept = 0;

	for (uint32_t i = 0; i < d->head.odd_count; i++) {
		if (d->odd[i].page - first >= count)
			d->odd[kept++] = d->odd[i];
	}
	memset(&d->odd[kept], 0, (d->head.odd_count - kept) * sizeof(d->odd[0]));
	d->head.odd_count = kept;
}

static int sync_odd(struct sim_nand_data *d)
{
	int rc = sync(d, &d->head.odd_count, sizeof(d->head.odd_count));

	return rc ? rc : sync(d, d->odd, sizeof(d->odd));
}

/* Whether a write of page n, or an erase of block n / 64, erase, is one f takes in */
static bool in(const struct sim_nand_filter *f, uint32_t n, bool erase)
{
	if (f->kind == (erase ? SIM_NAND_WRITES : SIM_NAND_ERASES))
		return false;
	if (f->pages == 0)
		return true;
	if (erase)
		return n + PAGES_PER_BLOCK > f->first && n < f->first + f->pages;
	return n - f->first < f->pages;
}

/*
 * A write of page n, or an erase of the block n is the first page of: counted, and whether it
 * is the one the power goes in
 */
static bool cut_now(struct sim_nand_data *d, uint32_t n, bool erase)
{
	if (erase)
		d->erases++;
	else
		d->writes++;
	if (in(&d->count, n, erase))
		d->counted++;
	if (d->cut.n == 0 || !in(&d->cut.filter, n, erase))
		return false;
	return --d->cut.n == 0;
}

/* The write or erase counted down to fails, if that is what was armed: the block worn out by it */
static bool fail_now(struct sim_nand_data *d, uint32_t block)
{
	if (d->cut.stop != SIM_NAND_CUT_FAIL)
		return false;
	LOG_INF("block %u goes bad", block);
	set_bit(d->worn, block, true);
	(void)sync(d, &d->worn[block / 8], 1);
	return true;
}

static void power_lost(const struct device *dev, uint32_t block, uint32_t page, bool erase)
{
	if (erase)
		LOG_INF("power cut erasing block %u", block);
	else
		LOG_INF("power cut writing block %u page %u", block, page);
	sim_nand_power_lost(dev);
}

__weak void sim_nand_power_lost(const struct device *dev)
{
	const struct sim_nand_data *d = dev->data;

	if (!d->cut.stop)
		sys_reboot(SYS_REBOOT_COLD);
	/* On 32-bit ARM SYS_EXIT takes the reason itself */
	semihost_exec((enum semihost_instr)SYS_EXIT, (void *)(uintptr_t)ADP_STOPPED_RUNTIMEERROR);
	for (;;)
		k_cpu_idle();
}

/* Page n's data and spare bytes as the chip holds them, before the ECC: 0xff if not written */
static int raw_read(struct sim_nand_data *d, uint32_t n, uint32_t offset, void *data, size_t len,
		    void *spare, size_t spare_len)
{
	int rc = 0;

	if (!bit(d->written, n)) {
		if (len)
			memset(data, 0xff, len);
		if (spare_len)
			memset(spare, 0xff, spare_len);
		return 0;
	}
	rc = sim_nand_store_read(DATA_OFF + (uint64_t)n * PAGE_SIZE + offset, data, len);
	if (rc == 0)
		rc = sim_nand_store_read(SPARE_OFF + (uint64_t)n * SPARE_SIZE, spare, spare_len);
	return rc;
}

/*
 * Bits wrong in [offset, offset + len) of ECC step s, as many as it has: spread over the step
 * the same way every read, so that a test sees the same wrong data twice
 */
static void flip(uint8_t *data, uint32_t offset, size_t len, uint32_t s, uint8_t bits)
{
	for (uint32_t k = 0; k < bits; k++) {
		uint32_t at = s * ECC_STEP + (k * 197u + 13u) % ECC_STEP;

		if (at >= offset && at - offset < len)
			data[at - offset] ^= 1u << (k % 8);
	}
}

static const struct nand_info *sim_nand_info(const struct device *dev)
{
	ARG_UNUSED(dev);
	return s_info;
}

static int read_unlocked(const struct device *dev, uint32_t block, uint32_t page, uint32_t offset,
			 void *data, size_t len, void *spare, size_t spare_len)
{
	struct sim_nand_data *d = dev->data;
	uint32_t n = page_no(block, page);
	const struct sim_nand_odd *o;
	int rc, most = 0;

	if (block >= BLOCKS || page >= PAGES_PER_BLOCK || offset > PAGE_SIZE ||
	    len > PAGE_SIZE - offset || spare_len > SPARE_SIZE || (data == NULL && len) ||
	    (spare == NULL && spare_len))
		return -EINVAL;
	d->reads++;
	rc = raw_read(d, n, offset, data, len, spare, spare_len);
	if (rc)
		return rc;
	o = odd_of(d, n);
	if (o == NULL)
		return 0;
	if (o->torn)
		return -EBADMSG;
	for (uint32_t s = 0; s < SIM_NAND_ECC_STEPS; s++) {
		if (o->flips[s] > SIM_NAND_ECC_BITS) {
			flip(data, offset, len, s, o->flips[s]);
			rc = -EBADMSG;
		} else if (o->flips[s] > most) {
			most = o->flips[s];
		}
	}
	return rc ? rc : most;
}

/* Page n written: data (or 0xff) and the spare bytes, the rest of them 0xff, half if torn */
static int put_page(struct sim_nand_data *d, uint32_t n, const void *data, const void *spare,
		    size_t spare_len, bool torn)
{
	uint8_t *p = d->page;
	int rc;

	if (data)
		memcpy(p, data, PAGE_SIZE);
	else
		memset(p, 0xff, PAGE_SIZE);
	memset(p + PAGE_SIZE, 0xff, SPARE_SIZE);
	if (spare)
		memcpy(p + PAGE_SIZE, spare, spare_len);
	if (torn)
		memset(p + PAGE_SIZE / 2, 0xff, PAGE_SIZE / 2 + SPARE_SIZE);
	rc = sim_nand_store_write(DATA_OFF + (uint64_t)n * PAGE_SIZE, p, PAGE_SIZE);
	if (rc == 0)
		rc = sim_nand_store_write(SPARE_OFF + (uint64_t)n * SPARE_SIZE, p + PAGE_SIZE,
					  SPARE_SIZE);
	if (rc)
		return rc;
	set_bit(d->written, n, true);
	rc = sync(d, &d->written[n / 8], 1);
	if (rc == 0 && torn) {
		struct sim_nand_odd *o = odd_new(d, n);

		/* No room: the page reads as written, which a test of a cut would notice */
		if (o != NULL) {
			o->torn = 1;
			rc = sync_odd(d);
		}
	}
	return rc;
}

static int write_unlocked(const struct device *dev, uint32_t block, uint32_t page, const void *data,
			  const void *spare, size_t spare_len)
{
	struct sim_nand_data *d = dev->data;
	uint32_t n = page_no(block, page);
	int rc;

	if (block >= BLOCKS || page >= PAGES_PER_BLOCK || spare_len > SPARE_SIZE ||
	    (spare == NULL && spare_len))
		return -EINVAL;
	if (bit(d->written, n)) {
		LOG_INF("block %u page %u written again without an erase", block, page);
		d->broken_rules++;
		return -EINVAL;
	}
	for (uint32_t p = page + 1; p < PAGES_PER_BLOCK; p++) {
		if (bit(d->written, page_no(block, p))) {
			LOG_INF("block %u page %u written after page %u", block, page, p);
			d->broken_rules++;
			return -EINVAL;
		}
	}
	if (cut_now(d, n, false) && !fail_now(d, block)) {
		if (d->cut.stop == SIM_NAND_CUT_WRONG) {
			static uint8_t wrong[SIM_MAX_PAGE];

			LOG_INF("block %u page %u written wrong, byte %u", block, page,
				d->cut.wrong_at);
			if (data)
				memcpy(wrong, data, PAGE_SIZE);
			else
				memset(wrong, 0xff, PAGE_SIZE);
			wrong[d->cut.wrong_at % PAGE_SIZE] ^= 0xff;
			return put_page(d, n, wrong, spare, spare_len, false);
		}
		put_page(d, n, data, spare, spare_len, true);
		power_lost(dev, block, page, false);
		return -EIO;
	}
	/* A write that fails leaves the page unreadable, written all the same */
	if (bit(d->worn, block)) {
		rc = put_page(d, n, data, spare, spare_len, true);
		return rc ? rc : -EIO;
	}
	return put_page(d, n, data, spare, spare_len, false);
}

/* Pages first to first + count of a block erased, and what was odd about them gone */
static int erase_pages(struct sim_nand_data *d, uint32_t block, uint32_t first, uint32_t count)
{
	uint32_t n0 = page_no(block, first);
	int rc;

	for (uint32_t i = 0; i < count; i++)
		set_bit(d->written, n0 + i, false);
	rc = sync(d, &d->written[n0 / 8], (n0 + count + 7) / 8 - n0 / 8);
	odd_drop(d, n0, count);
	return rc ? rc : sync_odd(d);
}

static int erase_unlocked(const struct device *dev, uint32_t block)
{
	struct sim_nand_data *d = dev->data;

	if (block >= BLOCKS)
		return -EINVAL;
	if (cut_now(d, page_no(block, 0), true) && !fail_now(d, block) &&
	    d->cut.stop != SIM_NAND_CUT_WRONG) {
		erase_pages(d, block, 0, PAGES_PER_BLOCK / 2);
		power_lost(dev, block, 0, true);
		return -EIO;
	}
	if (bit(d->worn, block))
		return -EIO;
	return erase_pages(d, block, 0, PAGES_PER_BLOCK);
}

static int is_bad_unlocked(const struct device *dev, uint32_t block)
{
	struct sim_nand_data *d = dev->data;
	uint8_t mark;
	int rc;

	if (block >= BLOCKS)
		return -EINVAL;
	rc = raw_read(d, page_no(block, 0), 0, NULL, 0, &mark, 1);
	return rc ? rc : mark != 0xff;
}

static int mark_bad_unlocked(const struct device *dev, uint32_t block)
{
	struct sim_nand_data *d = dev->data;
	uint32_t n = page_no(block, 0);
	static const uint8_t mark;

	if (block >= BLOCKS)
		return -EINVAL;
	/* Written: only the byte. Not: page 0 is written, all 0xff but for it. */
	if (bit(d->written, n))
		return sim_nand_store_write(SPARE_OFF + (uint64_t)n * SPARE_SIZE, &mark, 1);
	return put_page(d, n, NULL, &mark, 1, false);
}

static int wear_out_unlocked(const struct device *dev, uint32_t block)
{
	struct sim_nand_data *d = dev->data;

	if (block >= BLOCKS)
		return -EINVAL;
	set_bit(d->worn, block, true);
	return sync(d, &d->worn[block / 8], 1);
}

static int factory_bad_unlocked(const struct device *dev, uint32_t block)
{
	int rc = wear_out_unlocked(dev, block);

	return rc ? rc : mark_bad_unlocked(dev, block);
}

static int renew_unlocked(const struct device *dev, uint32_t block)
{
	struct sim_nand_data *d = dev->data;
	int rc;

	if (block >= BLOCKS)
		return -EINVAL;
	set_bit(d->worn, block, false);
	rc = sync(d, &d->worn[block / 8], 1);
	return rc ? rc : erase_pages(d, block, 0, PAGES_PER_BLOCK);
}

static int flip_unlocked(const struct device *dev, uint32_t block, uint32_t page, uint32_t step,
			 uint8_t bits)
{
	struct sim_nand_data *d = dev->data;
	uint32_t n = page_no(block, page);
	struct sim_nand_odd *o;

	if (block >= BLOCKS || page >= PAGES_PER_BLOCK || step >= SIM_NAND_ECC_STEPS)
		return -EINVAL;
	o = bits ? odd_new(d, n) : odd_of(d, n);
	if (o == NULL)
		return bits ? -ENOMEM : 0;
	o->flips[step] = bits;
	return sync_odd(d);
}

static int stats_unlocked(const struct device *dev, struct sim_nand_stats *st)
{
	struct sim_nand_data *d = dev->data;

	memset(st, 0, sizeof(*st));
	for (uint32_t n = 0; n < PAGES; n++)
		st->written += bit(d->written, n);
	for (uint32_t b = 0; b < BLOCKS; b++) {
		st->worn += bit(d->worn, b);
		st->marked += is_bad_unlocked(dev, b) == 1;
	}
	st->odd = d->head.odd_count;
	st->reads = d->reads;
	st->writes = d->writes;
	st->erases = d->erases;
	st->cut_in = d->cut.n;
	st->cut_stops = d->cut.stop;
	st->counted = d->counted;
	st->broken_rules = d->broken_rules;
	return 0;
}

/*
 * The callers keep their own calls from overlapping (janus/drivers/nand.h), but what breaks
 * the fake NAND comes from other threads, the debug commands' among them: one lock for all
 */
#define LOCKED(call)                                  \
	({                                            \
		struct sim_nand_data *_d = dev->data; \
		int _rc;                              \
		k_mutex_lock(&_d->lock, K_FOREVER);   \
		_rc = (call);                         \
		k_mutex_unlock(&_d->lock);            \
		_rc;                                  \
	})

/* The blocks the fake NAND never changes, as the devicetree has them */
NAND_PROTECTED_BLOCKS_DEFINE(DT_DRV_INST(0), s_protected);

/* sim_nand_open() */
static bool s_open;

/* Whether the block may be changed, unlocked being the one that is of a chip only read */
static bool writable(uint32_t block, uint32_t unlocked)
{
	if (s_open)
		return true;
	return s_info->read_only ? block == unlocked : !nand_protected(&s_protected, block);
}

/*
 * The one block of a chip only read that may be changed, into *unlocked, by the rule of
 * nand_unlock() and nand_early_unlock(), which each keep their own
 */
static int unlock(uint32_t block, uint32_t *unlocked)
{
	if (!s_info->read_only || (block != NAND_LOCKED && block >= s_info->blocks))
		return -EINVAL;
	if (block != NAND_LOCKED &&
	    nand_protected_span(&s_protected, PAGES_PER_BLOCK, s_info->pages_per_block, block))
		return -EACCES;
	*unlocked = block;
	return 0;
}

/* Blocks of the file to a block of the chip played */
static uint32_t span(void)
{
	return s_info->pages_per_block / PAGES_PER_BLOCK;
}

/* The file's block and page of a page of the chip played: false past the chip */
static bool at(uint32_t *block, uint32_t *page)
{
	if (*block >= s_info->blocks || *page >= s_info->pages_per_block)
		return false;
	*block = *block * span() + *page / PAGES_PER_BLOCK;
	*page %= PAGES_PER_BLOCK;
	return true;
}

static int sim_nand_read(const struct device *dev, uint32_t block, uint32_t page, uint32_t offset,
			 void *data, size_t len, void *spare, size_t spare_len)
{
	if (!at(&block, &page))
		return -EINVAL;
	return LOCKED(read_unlocked(dev, block, page, offset, data, len, spare, spare_len));
}

/* A change to block refused, said so: -EACCES, or 0 if it may be changed */
static int refused(const char *what, uint32_t block)
{
	if (block >= s_info->blocks || writable(block, s_unlocked))
		return 0;
	LOG_WRN("%s of block %u refused: %s", what, block,
		s_info->read_only ? "the chip is only read" : "protected");
	return -EACCES;
}

static bool sim_nand_may_change(const struct device *dev, uint32_t block)
{
	ARG_UNUSED(dev);
	return block < s_info->blocks && writable(block, s_unlocked);
}

static int sim_nand_unlock(const struct device *dev, uint32_t block)
{
	ARG_UNUSED(dev);
	return unlock(block, &s_unlocked);
}

static int sim_nand_write(const struct device *dev, uint32_t block, uint32_t page, const void *data,
			  const void *spare, size_t spare_len)
{
	int rc = refused("write", block);

	if (rc)
		return rc;
	if (!at(&block, &page))
		return -EINVAL;
	return LOCKED(write_unlocked(dev, block, page, data, spare, spare_len));
}

static int sim_nand_erase(const struct device *dev, uint32_t block)
{
	int rc = refused("erase", block);

	if (rc == 0 && block >= s_info->blocks)
		rc = -EINVAL;
	for (uint32_t i = 0; rc == 0 && i < span(); i++)
		rc = LOCKED(erase_unlocked(dev, block * span() + i));
	return rc;
}

static int sim_nand_is_bad(const struct device *dev, uint32_t block)
{
	return block < s_info->blocks ? LOCKED(is_bad_unlocked(dev, block * span())) : -EINVAL;
}

static int sim_nand_mark_bad(const struct device *dev, uint32_t block)
{
	int rc = refused("bad block mark", block);

	if (rc)
		return rc;
	return block < s_info->blocks ? LOCKED(mark_bad_unlocked(dev, block * span())) : -EINVAL;
}

void sim_nand_open(const struct device *dev, bool open)
{
	ARG_UNUSED(dev);
	s_open = open;
}

int sim_nand_wear_out(const struct device *dev, uint32_t block)
{
	return LOCKED(wear_out_unlocked(dev, block));
}

int sim_nand_factory_bad(const struct device *dev, uint32_t block)
{
	return LOCKED(factory_bad_unlocked(dev, block));
}

int sim_nand_renew(const struct device *dev, uint32_t block)
{
	return LOCKED(renew_unlocked(dev, block));
}

int sim_nand_flip(const struct device *dev, uint32_t block, uint32_t page, uint32_t step,
		  uint8_t bits)
{
	return LOCKED(flip_unlocked(dev, block, page, step, bits));
}

void sim_nand_cut(const struct device *dev, uint32_t n, bool stop)
{
	struct sim_nand_cut c = { .n = n, .stop = stop };

	sim_nand_cut_at(dev, &c);
}

void sim_nand_cut_at(const struct device *dev, const struct sim_nand_cut *c)
{
	struct sim_nand_data *d = dev->data;

	(void)LOCKED((d->cut = *c, 0));
}

void sim_nand_count(const struct device *dev, const struct sim_nand_filter *f)
{
	struct sim_nand_data *d = dev->data;

	(void)LOCKED((d->count = *f, d->counted = 0, 0));
}

int sim_nand_stats(const struct device *dev, struct sim_nand_stats *st)
{
	return LOCKED(stats_unlocked(dev, st));
}

/*
 * The file's meta, which the host made with the file (ports/host/sysflash.c), or the chip all
 * erased in a file that was empty or missing, as for a program with no /sys for the host to put
 * in: one of another chip, and the chip is not there. Then the host's power cut taken, all erased
 * if so configured, and the blocks bad from the factory marked.
 */
#if DT_INST_NODE_HAS_PROP(0, factory_bad_blocks)
/* The blocks bad from the factory, from the devicetree */
static const uint32_t s_factory_bad[] = DT_INST_PROP(0, factory_bad_blocks);
#endif

/* The meta in memory, by the early operations or the device's start; and the device up */
static bool s_loaded, s_ready;

/*
 * The file opened, and its meta read into d, made all erased first in a file that was empty: 0,
 * -ENODEV for a file of another chip, or the file's error
 */
static int load(struct sim_nand_data *d)
{
	struct sim_nand_head *m = &d->head;
	int rc;

	rc = sim_nand_store_open();
	if (rc)
		return rc;
	if (sim_nand_store_size() == 0) {
		/* A new file: the chip all erased, the file's holes taking no disk */
		memset(d->worn, 0, sizeof(d->worn));
		memset(d->written, 0, sizeof(d->written));
		memset(d->odd, 0, sizeof(d->odd));
		memset(m, 0, sizeof(*m));
		memcpy(m->magic, SIM_NAND_MAGIC, sizeof(m->magic));
		m->version = SIM_NAND_VERSION;
		m->page_size = PAGE_SIZE;
		m->spare_size = SPARE_SIZE;
		m->pages_per_block = PAGES_PER_BLOCK;
		m->blocks = BLOCKS;
		rc = sync_all(d);
		if (rc)
			return rc;
	}
	rc = sim_nand_store_read(META_OFF, m, sizeof(*m));
	if (rc || memcmp(m->magic, SIM_NAND_MAGIC, sizeof(m->magic)) != 0 ||
	    m->version != SIM_NAND_VERSION || m->page_size != PAGE_SIZE ||
	    m->spare_size != SPARE_SIZE || m->pages_per_block != PAGES_PER_BLOCK ||
	    m->blocks != BLOCKS || m->odd_count > SIM_NAND_ODD_PAGES ||
	    m->chip > SIM_NAND_CHIP_NO_SIZE) {
		LOG_INF("the flash file is not a fake NAND of this build's");
		return -ENODEV;
	}
	rc = sim_nand_store_read(META_OFF + sim_nand_worn_at(&s_g), d->worn, BLOCKS / 8);
	if (rc == 0)
		rc = sim_nand_store_read(META_OFF + sim_nand_written_at(&s_g), d->written,
					 PAGES / 8);
	if (rc == 0)
		rc = sim_nand_store_read(META_OFF + sim_nand_odd_at(&s_g), d->odd, sizeof(d->odd));
	/* The host's power cut, once: from the first operation on, an early one too */
	if (rc == 0 && m->armed.n) {
		d->cut = m->armed;
		memset(&m->armed, 0, sizeof(m->armed));
		rc = sync(d, &m->armed, sizeof(m->armed));
	}
	if (rc)
		return rc;
	if (m->chip < ARRAY_SIZE(s_infos))
		s_info = &s_infos[m->chip];
	s_loaded = true;
	return 0;
}

static int sim_nand_init(const struct device *dev)
{
	struct sim_nand_data *d = dev->data;
	struct sim_nand_head *m = &d->head;
	int rc;

	k_mutex_init(&d->lock);
	/* Again, the early operations' changes among it: the file has every one of them */
	rc = load(d);
	if (rc)
		return rc;
	if (m->chip == SIM_NAND_CHIP_NO_SIZE) {
		LOG_ERR("its size not known: not used");
		return -ENODEV;
	}
	if (IS_ENABLED(CONFIG_JANUS_NAND_SIM_ERASED_AT_BOOT)) {
		memset(d->worn, 0, sizeof(d->worn));
		memset(d->written, 0, sizeof(d->written));
		memset(d->odd, 0, sizeof(d->odd));
		m->odd_count = 0;
		rc = sync_all(d);
		if (rc)
			return rc;
	}
#if DT_INST_NODE_HAS_PROP(0, factory_bad_blocks)
	/* Marked once, kept by the file: one marked already is left as it is */
	for (size_t i = 0; i < ARRAY_SIZE(s_factory_bad); i++) {
		rc = is_bad_unlocked(dev, s_factory_bad[i]);
		if (rc == 0)
			rc = factory_bad_unlocked(dev, s_factory_bad[i]);
		if (rc < 0)
			return rc;
	}
#endif
	s_ready = true;
	return 0;
}

static struct sim_nand_data s_data;

int sim_nand_play(const struct device *dev, enum sim_nand_chip chip)
{
	struct sim_nand_data *d = dev->data;

	d->head.chip = (uint8_t)chip;
	if (chip < ARRAY_SIZE(s_infos))
		s_info = &s_infos[chip];
	s_unlocked = NAND_LOCKED;
	return LOCKED(sync(d, &d->head.chip, sizeof(d->head.chip)));
}

/* The block nand_early_unlock() unlocked, apart from the device's */
static uint32_t s_early_unlocked = NAND_LOCKED;

/*
 * Load the metadata on the first early access, before device initialization: -ENODEV for a chip
 * the early operations do not drive, its blocks not the board's, or not known
 */
static int early(void)
{
	int rc = s_loaded ? 0 : load(&s_data);

	if (rc)
		return rc;
	return s_data.head.chip == SIM_NAND_CHIP_KNOWN ||
			       s_data.head.chip == SIM_NAND_CHIP_UNLISTED ?
		       0 :
		       -ENODEV;
}

/* Under the device's lock once it is up, by itself before: PRE_KERNEL_1 has one context */
#define EARLY(call) (s_ready ? LOCKED(call) : (call))

int nand_early_geometry(struct nand_early_geometry *g)
{
	int rc = early();

	if (rc)
		return rc;
	g->page_size = PAGE_SIZE;
	g->pages_per_block = PAGES_PER_BLOCK;
	g->blocks = BLOCKS;
	g->read_only = s_info->read_only;
	return 0;
}

int nand_early_unlock(uint32_t block)
{
	int rc = early();

	return rc ? rc : unlock(block, &s_early_unlocked);
}

int nand_early_read(uint32_t page, void *buf, size_t len)
{
	const struct device *dev = DEVICE_DT_INST_GET(0);
	int rc = early();

	if (rc)
		return rc;
	if (page >= PAGES || len > PAGE_SIZE || (len && buf == NULL))
		return -EINVAL;
	return EARLY(read_unlocked(dev, page / PAGES_PER_BLOCK, page % PAGES_PER_BLOCK, 0, buf, len,
				   NULL, 0));
}

int nand_early_write(uint32_t page, const void *buf, size_t len)
{
	/* The page whole, as the device takes it: apart from the device's own */
	static uint8_t whole[SIM_MAX_PAGE];
	const struct device *dev = DEVICE_DT_INST_GET(0);
	int rc = early();

	if (rc)
		return rc;
	if (page >= PAGES || len > PAGE_SIZE || (len && buf == NULL))
		return -EINVAL;
	if (!writable(page / PAGES_PER_BLOCK, s_early_unlocked))
		return -EACCES;
	memset(whole, 0xff, PAGE_SIZE);
	if (len)
		memcpy(whole, buf, len);
	return EARLY(write_unlocked(dev, page / PAGES_PER_BLOCK, page % PAGES_PER_BLOCK, whole,
				    NULL, 0));
}

int nand_early_erase(uint32_t block)
{
	const struct device *dev = DEVICE_DT_INST_GET(0);
	int rc = early();

	if (rc)
		return rc;
	if (block >= BLOCKS)
		return -EINVAL;
	if (!writable(block, s_early_unlocked))
		return -EACCES;
	return EARLY(erase_unlocked(dev, block));
}

static DEVICE_API(nand, sim_nand_api) = {
	.info = sim_nand_info,
	.read = sim_nand_read,
	.write = sim_nand_write,
	.erase = sim_nand_erase,
	.is_bad = sim_nand_is_bad,
	.mark_bad = sim_nand_mark_bad,
	.may_change = sim_nand_may_change,
	.unlock = sim_nand_unlock,
};

DEVICE_DT_INST_DEFINE(0, sim_nand_init, NULL, &s_data, NULL, POST_KERNEL,
		      CONFIG_JANUS_NAND_SIM_INIT_PRIORITY, &sim_nand_api);
