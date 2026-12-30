/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The boot loader's start from the NAND (the boot loader at 0x20020000), see vendor_boot.c: played
 * on the host for the boot check (ports/host/bootcheck.c). Its own revision of sifli_bbm, not
 * hal_sifli's: the tables are picked otherwise, and nothing is ever written to the NAND. Not
 * reentrant: one caller at a time.
 */
#ifndef JBM_VENDOR_VENDOR_BOOT_H
#define JBM_VENDOR_VENDOR_BOOT_H

#include <stdint.h>

/*
 * The caller's: page of block blk read, its data, 2048 bytes, and its first spare_len spare
 * bytes; 2048, or 0 where the boot loader's HAL read fails, the ECC beaten among it
 */
int vb_read_page(int blk, int page, uint8_t *data, uint8_t *spare, int spare_len);

/*
 * The caller's: the boot loader stops for good, a "b ." at addr in it, for why. It does not
 * return. addr 0xffffffff is no loop of the boot loader's, but a state it would go on from by
 * writing past a buffer of its, which the model does not follow.
 */
void vb_hang(uint32_t addr, const char *why) __attribute__((noreturn));

/* The NAND's size the boot loader's table of chips gives for its ID; 0 for one not in it */
uint32_t vb_nand_size(const uint8_t id[3]);

/* What the boot loader comes to */
enum vb_outcome {
	/* It loads the image and starts it */
	VB_STARTS,
	/* No ftab at 0x0 after five tries: boot_error('C'), the watch restarts */
	VB_NO_FTAB,
	/* The image is encrypted: checked against the eFuse's key, which is not modelled */
	VB_ENCRYPTED,
};

struct vb_boot {
	enum vb_outcome outcome;
	/* The backup at 0x20000 taken over the ftab at 0x0 */
	int by_backup;
	/* The partition started, its NAND address, where it is loaded to, its length */
	uint32_t part, base, xip, length;
	/* The bytes read of it, length unless a page failed; the image, malloc()ed */
	uint32_t loaded;
	uint8_t *image;
};

/*
 * The boot loader's start on a NAND of size bytes: sifli_bbm's start, then the ftab and the
 * image, read through the table. Returns o->outcome; a loop of the boot loader's is vb_hang().
 */
enum vb_outcome vb_boot(uint32_t size, struct vb_boot *o);

/*
 * sifli_bbm's start alone on a NAND of size bytes, the table taken as vb_boot() takes it: then
 * vb_read() and vb_phys_block() read as the boot loader does
 */
void vb_bbm_start(uint32_t size);

/* The physical block the boot loader reads logical block blk from; -1 past the user area */
int vb_phys_block(uint16_t blk);

/* The boot loader's read of size bytes at the NAND's addr: the bytes read, up to the first
 * page that does not read whole */
uint32_t vb_read(uint32_t addr, uint8_t *buf, uint32_t size);

/*
 * The table the boot loader went by, its first copy as it took it, and the blocks it took each
 * copy from (cur_blk, 0 if it took none)
 */
const uint8_t *vb_table(uint16_t blocks[2]);

/* The table's layout, Sifli_NandBBM's */
#define VB_TABLE_VERSION 0x04
#define VB_TABLE_BAD	 0x08
#define VB_TABLE_FREE	 0x0a
#define VB_TABLE_NEXT	 0x0c
#define VB_TABLE_MAP	 0x18
#define VB_TABLE_ENTRIES 124

#endif /* JBM_VENDOR_VENDOR_BOOT_H */
