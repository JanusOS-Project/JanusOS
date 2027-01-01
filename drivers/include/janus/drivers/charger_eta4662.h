/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief The ETA4662 charger (drivers/charger/charger_eta4662.c) beyond Zephyr's charger interface:
 * a chip held as it was found (CONFIG_CHARGER_ETA4662_AS_FOUND), and set up once its owner knows
 * the watch and its battery.
 *
 * A chip that is held is only read. Its properties read as ever, and its notifiers may be set, to
 * be called once it is set up. Its current and charging on or off are refused with -EACCES.
 */
#ifndef DRIVERS_CHARGER_ETA4662_H
#define DRIVERS_CHARGER_ETA4662_H

#include <zephyr/device.h>

/**
 * @brief Set a held chip up, as its driver does at boot without CONFIG_CHARGER_ETA4662_AS_FOUND:
 * its limits with CONFIG_CHARGER_ETA4662_SETUP, charging on, and its interrupt. It waits for the
 * bus. For one thread at a time: nothing here locks. Another may use the charger meanwhile. It
 * reads as ever, and its current and charging on or off are refused with -EACCES until the last
 * write of the setup is done: what was asked for before is not made up for, and the caller sets the
 * current afterwards, 8 mA after CONFIG_CHARGER_ETA4662_SETUP.
 *
 * After an error the chip is held still, and the next call does all of the setup again. Charging
 * may be off until then: the setup turns it off before it writes the limits.
 *
 * @param dev An eta,eta4662.
 *
 * @retval 0 It is set up; also if it was already, nothing written then.
 * @retval -ENODEV The device is not ready: the chip did not answer, or is another part.
 * @retval <0 Another errno, of the bus or of the interrupt's pin.
 */
int eta4662_set_up(const struct device *dev);

#endif /* DRIVERS_CHARGER_ETA4662_H */
