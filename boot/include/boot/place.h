/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief Where a program goes in a PSRAM that holds both JBM and the program it starts, as the
 * watch's (boards/hk/hk10promax/psram.ld): a JBM at the bottom, in the room of its slot, and
 * JanusOS at the top, in a code slot's room, its image ending where the PSRAM does, which JBM's
 * data stops short of. A program is placed by its length, and goes only where it is linked to run,
 * as its reset vector tells: one linked elsewhere, as a JanusOS linked at the bottom would run over
 * JBM that starts it, is refused.
 *
 * JanusOS's room is its code rounded up to BOOT_JANUS_ALIGN (ports/hk10promax/code_offset.cmake)
 * and its image fills it to the top: one of another length does not end where it is linked to.
 */
#ifndef JANUS_BOOT_PLACE_H_
#define JANUS_BOOT_PLACE_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** What JanusOS's image's length is a multiple of: its room at the top. */
#define BOOT_JANUS_ALIGN 0x10000

/** @brief A PSRAM programs are placed in, on the code bus. */
struct boot_psram {
	/** Its first byte's address. */
	uint32_t at;
	/** Its size in bytes. */
	uint32_t size;
	/** JBM's room at the bottom: its slot's size. */
	uint32_t jbm;
	/** JanusOS's room at the top: a code slot's size. */
	uint32_t janus;
};

/**
 * @brief Where a program runs.
 *
 * @param psram The PSRAM.
 * @param image The program, a Cortex-M image, its vector table first.
 * @param len Its length in bytes.
 * @param jbm Whether it is a JBM, or JanusOS.
 * @param at Set to where it goes, on the code bus, whether it is linked there or not.
 * @retval 0 It goes at @p at.
 * @retval -EINVAL @p len is not that of a program, or is more than its room.
 * @retval -ENOEXEC It is not linked to run at @p at: its reset vector is elsewhere, or, for
 *                  JanusOS, its length is not a multiple of BOOT_JANUS_ALIGN.
 */
int boot_place(const struct boot_psram *psram, const void *image, size_t len, bool jbm,
	       uint32_t *at);

#ifdef __cplusplus
}
#endif

#endif /* JANUS_BOOT_PLACE_H_ */
