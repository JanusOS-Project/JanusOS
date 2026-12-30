/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief Background services: starting them, and waiting for what they load at boot.
 *
 * The services run on one work queue of their own, the system work queue, and talk to the rest
 * of the system only through the datacenter: their topics, and the commands they handle. Under
 * them is the storage subsystem, which has the only thread that writes to the flash. Nothing but
 * main and the QEMU port sees this header; the layers above see none of the services'
 * functions.
 */
#ifndef SERVICES_SERVICES_H
#define SERVICES_SERVICES_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Start the background services.
 *
 * Starts the storage subsystem first, then makes the system work queue and starts each service:
 * their command handlers are in place when this returns, system/device is published, and their
 * first work is queued, such as loading what they keep in storage. Nothing here waits for that
 * work, nor reads the flash.
 *
 * Call once, after dc_init() and before osal_kernel_start().
 *
 * @param user_later Leave the flash the values are kept on alone, until it is attached: on a
 *                   trial run of Janus, whose partition still holds the watch's own firmware. The
 *                   services then load nothing and start from their defaults, as on a new watch,
 *                   and what they save waits; erasing and flushing fail.
 * @retval 0  Started.
 * @retval -1 A work queue, an executor or a service could not be set up; the reason is printed.
 */
int services_start(bool user_later);

/**
 * @brief Have files put on /user each time it begins empty, before anything is read from it.
 *
 * For the RAM image, whose /user is a volume in RAM with the system's files on it
 * (main/ram_image.c). Before services_start().
 *
 * @param fill Called on the storage thread once /user is mounted, and again after
 *             services_erase_storage(). It returns 0, or anything else if /user is to count as not
 *             mounted.
 */
void services_fill_user(int (*fill)(void));

/**
 * @brief Make the flash the values are kept on the services', after services_start(true).
 *
 * For the boot, once a trial run of Janus is confirmed: the partition is given a new, empty
 * file system, whatever it held, and mounted, on the storage thread; then what the services
 * saved meanwhile is written. Returns at once.
 *
 * @param done Called on the storage thread once it is over, with 0, or -1 if the partition
 *             could not be formatted or mounted, the reason printed; then the services go on
 *             as with a broken flash. Not called if this returns -1.
 * @param user For @p done.
 * @retval 0  Asked.
 * @retval -1 Called before services_start(), or a second time, or @p done is NULL.
 */
int services_attach_user(void (*done)(int rc, void *user), void *user);

/**
 * @brief Wait until the services have loaded and published what they keep in storage.
 *
 * For the boot thread, before it starts the UI, so that its first frame has the settings. A
 * service that has not loaded its values by the timeout publishes its defaults before this
 * returns, a line is printed for it, and it publishes the real values once loaded.
 *
 * Not from an interrupt, and only after services_start().
 *
 * @param timeout_ms The longest wait, CONFIG_JANUS_SVC_BOOT_WAIT_MS at boot; 0 does not wait.
 * @retval 0  Every service has published what it loaded.
 * @retval -1 The timeout passed first; those not done have published their defaults.
 */
int services_wait_ready(uint32_t timeout_ms);

/**
 * @brief Have the services store what they keep for a restart, and end the link, before the board
 * turns off.
 *
 * For the port, before it takes the power away; system/reboot does the same itself. That is the
 * history of steps with CONFIG_JANUS_HEALTH_HISTORY_SAVE and the power diary with
 * CONFIG_JANUS_USAGE_SAVE, and nothing without them. A value saved in the last
 * CONFIG_JANUS_STORAGE_SAVE_DELAY_MS is not written sooner by this.
 *
 * With CONFIG_JANUS_COMPANION the link ends after that. A phone hears why, and does not miss the
 * watch only seconds later. Usually that takes a tenth of a second.
 *
 * Waits for the system work queue, 1.1 s at most, whatever the flash does, and 1.2 s more at most
 * for the link, whatever the phone does. From a thread, but not one of the services'. The services
 * go on afterwards, in case the board does too; the link does not.
 */
void services_stopping(void);

/**
 * @brief Erase everything the services keep in storage, as on a new watch.
 *
 * For the simulator's debug command. Values saved and not written yet are dropped, and the flash
 * they are kept on is erased and given an empty file system, on the storage thread; the caller
 * waits for it. The services go on with the values they have: they only start from their
 * defaults once the firmware starts over. What they save from now on is kept.
 *
 * Not from an interrupt, nor from a callback of storage's.
 *
 * @retval 0  Erased.
 * @retval -1 The flash could not be erased or mounted again, the reason is printed; or the call
 *            was made from a callback of storage's.
 */
int services_erase_storage(void);

/**
 * @brief Write what the services saved and storage has not written yet, now.
 *
 * For the simulator's debug command, so that a test knows the values are in the flash rather
 * than waiting the delay storage writes them after. The caller waits until they are written.
 *
 * Not from an interrupt, nor from a callback of storage's.
 *
 * @retval 0  Everything saved is in the flash.
 * @retval -1 Some value could not be written; it waits to be tried again.
 */
int services_flush_storage(void);

/**
 * @brief Have storage turn down every key not posted already, or stop.
 *
 * For the simulator's debug command, so that a test sees what the gui does when storage has no
 * room for its values, and what it does once there is room again. While refusing, sto_kv_post()
 * answers a new key as when every posted entry is taken, STO_EFULL, and keeps nothing of it; a
 * key still posted is replaced as usual. What was posted before is taken in and written as
 * usual, and so are saves.
 *
 * @param refuse Whether to turn new keys down from now on.
 */
void services_refuse_posts(bool refuse);

/**
 * @brief Read the battery and the charger now, not at the next sample.
 *
 * For the simulator's debug command, which changes them in one stroke: no charge does that on a
 * watch, whose service reads it once in CONFIG_JANUS_POWER_POLL_S. Returns at once; what has
 * changed is published on the system work queue.
 */
void services_read_battery(void);

/**
 * @brief Have the day's steps be this many from now on.
 *
 * For the simulator's debug command, where nobody walks. More than there are count as walked just
 * now; of fewer, the last ones of the day are taken back, and so the history has them no more
 * either. What the step sensor counts next is added as usual.
 *
 * Not from an interrupt.
 *
 * @param steps The steps of the day.
 */
void services_set_steps(uint32_t steps);

#ifdef __cplusplus
}
#endif

#endif /* SERVICES_SERVICES_H */
