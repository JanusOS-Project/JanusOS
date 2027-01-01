/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * Between the start's files: the boot's decision (start.c), bringing the screen, its touch panel
 * and the link up (wake.c), the charger (power.c) and leaving JBM (launch.c).
 */
#ifndef JBM_START_INTERNAL_H
#define JBM_START_INTERNAL_H

#include "jbm/session/session.h"

#include "boot/record.h"

#include <stdbool.h>
#include <stdint.h>

struct device;

/*
 * Bring up the screen and Bluetooth, which the silent start never does: the model told, to the
 * web page too. The screen may not come up, and JBM goes on without it, as without the battery's
 * charge or the charger.
 *
 * @param menu True where the menu, or an error screen, follows at once: JBM is then up only once
 *             the web page is let in, as wake_page() has it. False where something is done
 *             first, the page finding the watch meanwhile, and wake_page() is called after it; and
 *             on a trial start that goes on to JanusOS, which clears the count itself (launch.c):
 *             nothing is waited for on a start no one is there for.
 *
 * On a watch JBM does not know, which may be backed up but is written nothing, returns why it
 * does not know it; else NULL.
 */
const char *wake(bool menu);

/*
 * JBM is up only once the web page is connected and the user has let it in, now or before the
 * restart that led here (link_client_trusted()), and only then, the count of starts cleared
 * (fallback.h): wait up to CONFIG_JBM_PAGE_WAIT_S from wake(), counted from the power coming on,
 * then clear it. No page by then, and the start counts as one that failed, the watch restarted
 * at once; no Bluetooth, and the same, restarted after CONFIG_JBM_ALONE_RESTART_S. On a watch JBM
 * installs nothing on, where a client was let in before, there is no end to the wait.
 */
void wake_page(void);

/*
 * The touch panel, or NULL in a build without one. Its controller has its supply from the display,
 * and a reset without that is lost on it: so wake() starts it, once the display is up, and
 * parts_start() (power.c) leaves it alone. With no display it stays off.
 */
extern const struct device *const start_touch;

/*
 * Stopped before another program is started without a reset: its driver reads the controller all
 * the time, and a transfer under way would be left to that program. True if it ran, and is to run
 * again with touch_start() where JBM goes on after all.
 */
bool touch_stop(void);
void touch_start(void);

/*
 * The charger is set up on a watch JBM took over for certain or installs on. On any other it is
 * left as the watch's own firmware left it, not one register written: the limits are for the HK10's
 * battery, and the chip does not tell which watch it is in. The two are asked at two times, for the
 * model may take much of the watch's own firmware read, seconds of it, for which the screen and
 * the motor are not to wait. A wake-up that may turn the watch off again asks for the model at
 * once, and has the charger set up by it (power_on_check()).
 */

/*
 * First, before the start's thread, a silent start among it: set up if takeover_certain_raw(), a
 * few pages read. After region_init(), whose places it goes by, with a flash device or without.
 */
void charger_if_taken_over(void);

/*
 * Then, once model_detect() has the model, the screen up and the gui thread running: set up if
 * known, whether JBM installs on it, unless it is already, and tried again if it failed before;
 * then the current again for the screen as it is. One nothing was tried on is left as it was found,
 * and the log says so, with why, model_detect()'s reason.
 */
void charger_if_known(bool known, const char *why);

/*
 * Start a slot's JanusOS, its program code, counted in the boot state as one more start of that
 * slot that JanusOS has not yet come up from, the count of another slot dropped, JBM's own count
 * cleared: does not come back but on a failure. Without a boot state, as on mps2, nothing counts
 * and every start is the first.
 */
int start_janus(uint8_t slot, const struct boot_rec_image *code);

/*
 * In PRE_KERNEL_1, the start counted past CONFIG_JBM_START_LIMIT: back to what ran before, the
 * NAND raw, and the watch restarted. Returns only if it cannot, nothing written: the error, and
 * why in *why, for the caller to say once the log is up (fallback.h)
 */
int early_back(const char **why);

/* Act on how the session ended: restart, power off or start what it says */
_Noreturn void launch(struct session_result r);

#endif /* JBM_START_INTERNAL_H */
