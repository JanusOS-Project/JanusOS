/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * A fake MPI2 with a fake SPI NAND on it, which the watch's own sources drive (driver.c, early.c):
 * their register accesses, cache maintenance and waits come here in place of the hardware. The
 * chip keeps an SPI NAND's rules as the sources rely on them: WRITE ENABLE before every change,
 * block protection, OTP mode, a status that is busy for a while; and it misbehaves as told.
 */
#ifndef TESTS_NAND_MPI_FAKE_MPI_H
#define TESTS_NAND_MPI_FAKE_MPI_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* What the chip is, and what is wrong with it */
struct fake_chip {
	uint8_t id[3];
	/* It gives its ID after an address byte only, the last way it is asked */
	bool id_after_address;
	uint32_t page_size;
	uint32_t pages_per_block;
	uint32_t blocks;
	/* The block protection and the mode register it powers up with */
	uint8_t protect;
	uint8_t mode;
	/* It reads its cache on four lines, as the window is set: else such a read is garbage */
	bool quad;
	/* No parameter page: page 1 reads all 0xff in OTP mode too */
	bool no_page;
	/* Each copy of the parameter page with a bit wrong */
	bool bad_crc;
	/* OTP_EN does not stay set: a chip with no OTP mode */
	bool no_otp;
	/* Once set, OTP_EN is only left by RESET */
	bool otp_until_reset;
	/* Nor by RESET */
	bool otp_for_good;
	/* Busy for good once a page has been read in OTP mode */
	bool busy_after_page;
	/* Busy for good from the first command on */
	bool busy;
	/* No command of MPI2's is ever done */
	bool no_answer;
	/* The nth PROGRAM EXECUTE or BLOCK ERASE from now fails, 1 the next; 0 none */
	unsigned int fail_change;
};

/* What was done with it since fake_start() */
struct fake_log {
	/* Register accesses, writes and reads, and a CRC-32 of each one's kind, offset and value */
	uint32_t accesses;
	uint32_t trace;
	/* Commands that change the chip, taken or not: BLOCK ERASE and PROGRAM EXECUTE */
	unsigned int erases, programs;
	/* Of them, those the block protection or a missing WRITE ENABLE turned down */
	unsigned int refused;
	/* The blocks they were for, the first and the last: UINT32_MAX and 0 for none */
	uint32_t block_min, block_max;
	/* Pages read in OTP mode, and changes and page reads of other pages tried in it */
	unsigned int otp_reads, otp_wrong;
	/* Loads on four lines */
	unsigned int quad;
	/* Commands not in an SPI NAND's set, or sent in another form than it takes */
	unsigned int unknown;
};

/* A chip c on MPI2, all erased, MPI2 as the watch's boot loader leaves it */
void fake_start(const struct fake_chip *c);
/* What the sources have done since */
const struct fake_log *fake_log(void);
/* The log from nothing, the chip as it is */
void fake_log_clear(void);
/* A page's bytes as the chip holds them, its first 2 KB; NULL for one of no block in use */
const uint8_t *fake_page(uint32_t block, uint32_t page);
/* The chip's registers now, by address: 0xa0 the protection, 0xb0 the mode */
uint8_t fake_feature(uint8_t reg);
/* MPI2's registers for its window, the read from the cache: whether they are as they began */
bool fake_window_kept(void);

/* What the sources call in place of the hardware */
uint32_t fake_read32(uintptr_t addr);
void fake_write32(uint32_t value, uintptr_t addr);
void fake_invalidate(void *addr, size_t size);
void fake_busy_wait(uint32_t us);
/* A cycle counter that runs as it is read */
struct fake_dwt {
	uint32_t CTRL;
	uint32_t CYCCNT;
};
struct fake_dwt *fake_dwt(void);

#endif /* TESTS_NAND_MPI_FAKE_MPI_H */
