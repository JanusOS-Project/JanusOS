/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief How this boot of JanusOS came: started by JBM from a slot the boot record has confirmed,
 * or on trial (boot). On trial, until a JanusOS was confirmed once, /user still holds the original
 * data and is left alone; once JanusOS is up, it confirms its slot in the boot record, then, the
 * first time, erases the crash record and the log and formats /user, and records that in the boot
 * record. The same thread finds the version of the JBM beside this JanusOS, system/boot_manager.
 * Built with CONFIG_JANUS_BOOT; used by main.c only, which calls the three below in order.
 *
 * The crash record and the log lie over the original sys volume: like /user, nothing may write
 * them before USER_READY, which is when /user is attached (services_attach_user()).
 *
 * A RAM image (CONFIG_JANUS_RAM_IMAGE) runs from no slot and has /user in RAM. There the calls do
 * nothing of this: the version of JBM is published as not known, and confirm_boot() is false.
 */
#ifndef SERVICES_CONFIRM_H
#define SERVICES_CONFIRM_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Read the ftab, the boot state and the boot record, before services_start(), and say
 * whether the services are to leave /user alone for now: on trial, or confirmed without /user
 * formatted yet.
 *
 * @return true if they are to leave it alone.
 */
bool confirm_boot(void);

/**
 * @brief On the boot thread, before it waits for the services: what this boot does about /user.
 * Start the thread that says JanusOS is up once the UI is, and confirms a trial, and that publishes
 * system/boot_manager after the first frame, or some seconds later without one; confirmed without
 * /user formatted, as when the power went in the middle of a confirmation, erase the crash record
 * and the log and format /user now.
 */
void confirm_start(void);

/**
 * @brief The UI has drawn its first frame, the root up: JanusOS is up, which clears JBM's count of
 * failed boots, and a trial confirms itself. From any thread; main.c calls it after the first frame
 * (gui_after_frame()), the services seeing nothing of the gui.
 */
void confirm_ui_up(void);

/**
 * @brief The slot this JanusOS runs from, once it is confirmed there, at boot or since: a
 * BOOT_TARGET_* of boot/record.h, BOOT_TARGET_NONE until then, or for none.
 *
 * @return The slot.
 */
uint8_t confirm_running_slot(void);

/**
 * @brief Whether the boot record said at this boot that /user is JanusOS's, formatted by it before.
 *
 * @return true if it did, whether /user can be read now or not.
 */
bool confirm_user_ready(void);

#ifdef __cplusplus
}
#endif

#endif /* SERVICES_CONFIRM_H */
