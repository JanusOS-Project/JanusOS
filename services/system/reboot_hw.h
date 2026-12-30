/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The reboot's backend, in zephyr/reboot_hw.c: restarting the board now. On the system work
 * queue only.
 */
#ifndef SERVICES_SYSTEM_REBOOT_HW_H
#define SERVICES_SYSTEM_REBOOT_HW_H

/* Restart the board, into JanusOS again through JBM; does not return */
_Noreturn void reboot_hw_now(void);

#endif /* SERVICES_SYSTEM_REBOOT_HW_H */
