/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief Starting JanusOS from one of its slots, on trial or not.
 *
 * JBM runs first at every boot. It reads the boot record (boot/record.h) and
 * the boot state (boot/state.h), chooses the JanusOS to start (boot/select.h), counts the start
 * in the boot state against that slot, and starts it from RAM; JanusOS that comes up says so,
 * clearing the count, and one on trial confirms itself in the boot record. Both programs link
 * this library (janus_boot).
 */
#ifndef BOOT_BOOT_H
#define BOOT_BOOT_H

#include "boot/record.h"

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/** The exit status of a simulator's program that asks for JanusOS: boot_trial_start(). */
#define BOOT_EXIT_TRIAL 77
/** The same, for JBM's new slot on trial. */
#define BOOT_EXIT_JBM 78

/**
 * @brief JBM's room in RAM for a program it starts.
 *
 * On the watch the room at the top of the PSRAM that JanusOS runs from, a code slot's, which the
 * JBM's data stops short of (boot/place.h): JanusOS is started where it is, at the room's
 * end, a new JBM copied from it over the running one. QEMU reserves an equivalent
 * buffer only for the JBM RAM-load build.
 *
 * @param size Set to its size, 0 if there is none.
 * @return Where it is.
 */
void *boot_stage(size_t *size);

/**
 * @brief Whether a program goes where it runs, as its first bytes tell (boot/place.h).
 *
 * On the watch JanusOS goes at the top of the PSRAM, a JBM at the bottom, each linked to
 * run there: one that is not, as a JanusOS linked at the bottom, which would run over the
 * JBM, is refused, before it is written anywhere. QEMU checks only the length.
 *
 * @param head The program's first 8 bytes at least, its stack pointer and reset vector.
 * @param len The program's length in bytes.
 * @param jbm Whether it is a JBM, or JanusOS.
 * @retval 0 It goes where it runs.
 * @retval -EINVAL @p len is not that of a program, or is more than its room.
 * @retval -ENOEXEC It is not linked to run where it goes.
 */
int boot_image_check(const void *head, size_t len, bool jbm);

/**
 * @brief The same for a program that may be either: where it goes, at the top as JanusOS or at
 *        the bottom as a JBM, as it is linked.
 *
 * @param head The program's first 8 bytes at least.
 * @param len The program's length in bytes.
 * @param jbm Set to whether it goes at the bottom.
 * @retval 0 It goes where it runs.
 * @retval -EINVAL @p len is not that of a program, or is more than its room.
 * @retval -ENOEXEC It is linked to run neither at the top nor at the bottom.
 */
int boot_image_where(const void *head, size_t len, bool *jbm);

/**
 * @brief Start JanusOS from JBM's RAM, for JBM, in place of itself.
 *
 * On the watch the program, of len bytes at image in the stage, is moved to the stage's end,
 * where it runs (boot_image_check()), and started there by a few instructions in the SRAM, as a
 * reset would, told it is no slot's (boot_started_as()). The QEMU RAM test exits with
 * BOOT_EXIT_TRIAL. Nothing is counted in the boot state, nor recorded.
 *
 * @param image The program, a Zephyr image linked to run at the top of the PSRAM.
 * @param len Its length in bytes, at most the stage's.
 * @return Does not return when the program starts.
 * @retval -EINVAL @p len is not that of a program, or is larger than the stage.
 * @retval -ENOEXEC It is not linked to run where it goes.
 * @retval -ENOSYS Not on this board.
 */
int boot_ram_start(const void *image, size_t len);

/**
 * @brief The same, for a new JBM: on the watch it is copied over the running one, at the
 *        bottom of the PSRAM, by the instructions in the SRAM. The QEMU test exits
 *        with BOOT_EXIT_JBM.
 *
 * @param image The new JBM.
 * @param len   Its bytes.
 *
 * @return As boot_ram_start().
 */
int boot_ram_start_jbm(const void *image, size_t len);

/**
 * @brief Start a program in the stage where it is linked to run, for JBM's load into
 *        RAM: at the top of the PSRAM, as JanusOS is started, or at the bottom, over the
 *        JBM, as a new JBM is.
 *
 * Told it is no slot's; the watchdog left running, for the program to go on feeding. QEMU treats
 * the test image as JanusOS.
 *
 * @param image The program, at the start of the stage.
 * @param len Its length in bytes, at most the stage's.
 * @return Does not return when the program starts.
 * @retval -EINVAL @p len is not that of a program, or is larger than the stage.
 * @retval -ENOEXEC It is linked to run neither at the top nor at the bottom.
 * @retval -ENOSYS Not on this board.
 */
int boot_ram_run(const void *image, size_t len);

/**
 * @brief Start JanusOS, or JBM, from its slot, for JBM, once it counted the
 *        start.
 *
 * The slot's program is checked against @p code first. On the watch it is read into the stage,
 * JanusOS at its end, where it runs, and checked there, and started, as boot_ram_start() starts a
 * program, but told it is the slot's (boot_started_as()). QEMU reports the
 * handoff through semihosting with BOOT_EXIT_TRIAL or BOOT_EXIT_JBM.
 *
 * @param slot One of JanusOS's slots, or of JBM's, which a simulator's program ends for
 *        with BOOT_EXIT_JBM.
 * @param code The program's length and CRC, as the boot record has them.
 * @return Does not return when JanusOS starts.
 * @retval -EINVAL The length is not that of a program, or is larger than the stage.
 * @retval -EBADMSG What the slot holds is not the program the record has.
 * @retval -ENOEXEC It is not linked to run where it goes.
 * @retval <0 The flash's error.
 */
int boot_trial_start(enum boot_target slot, const struct boot_rec_image *code);

/**
 * @brief For JanusOS: the slot JBM started it as, said once.
 *
 * On the watch JBM leaves it in the SRAM as it starts JanusOS; a program started
 * otherwise, by JBM from RAM (boot_ram_start()) or by tools/ramboot, is no slot's. A simulator
 * whose devicetree has a boot_handoff, a zephyr,retention area of 8 bytes, is told there by the
 * host, which starts the program in JBM's place.
 *
 * @param slot Set to the slot, BOOT_TARGET_NONE for none.
 * @retval 0 JBM started this program.
 * @retval -ENOENT JBM did not: no slot.
 * @retval -ENOTSUP This board has no handoff record.
 * @retval <0 The retained memory's error, on a simulator.
 */
int boot_started_as(uint8_t *slot);

#ifdef __cplusplus
}
#endif

#endif /* BOOT_BOOT_H */
