/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The power service's backend, in zephyr/gauge.c: the battery's fuel gauge and, if the board
 * has one, its charger. Called on the system work queue only.
 */
#ifndef SERVICES_POWER_POWER_HW_H
#define SERVICES_POWER_POWER_HW_H

#include <stdint.h>

/* One reading of the battery */
struct power_sample {
	/* Charge, 0 to 100 */
	uint8_t percent;
	/* enum dc_charge */
	uint8_t charge;
	/* enum dc_supply, from the separate charger online property */
	uint8_t supply;
	uint16_t millivolts;
#ifdef CONFIG_JANUS_POWER_MONITOR
	uint8_t quality;
#endif
};

/*
 * Find the fuel gauge (alias fuel-gauge0) and the charger (alias charger0, if any). changed is
 * called when the charger says it was plugged in, unplugged or is full, maybe in an interrupt,
 * so it may only submit work. A board without a charger never calls it: power then sees those
 * changes at its next sample.
 *
 * Returns 0, or -1 if there is no fuel gauge or it is not ready.
 */
int power_hw_init(void (*changed)(void));

/*
 * Read the battery: the gauge's charge and voltage; whether it charges from the charger's
 * state or the gauge's current. Without either reading, charge is DC_CHARGE_UNKNOWN.
 *
 * Returns 0, or -1 if the gauge could not be read.
 */
int power_hw_read(struct power_sample *s);

/*
 * Set the charger's fast charge current, in mA.
 *
 * Returns 0, or -1 if there is no charger or it does not take it.
 */
int power_hw_charge_ma(unsigned int ma);

#endif /* SERVICES_POWER_POWER_HW_H */
