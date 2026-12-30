/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The simulator's battery as the board has it (boards/janus/janus-sim.dtsi), for the debug
 * commands and the tests that change it through Zephyr's emulators: its voltage on the emulated
 * ADC, a raw step a millivolt of the battery (adc_emul_const_raw_value_set() on SIM_VBAT_ADC's
 * SIM_VBAT_CHANNEL), and the charger, the emulated ETA4662 (SIM_CHARGER,
 * janus/drivers/emul_eta4662.h).
 */
#ifndef PORTS_SIM_SIM_VBAT_H
#define PORTS_SIM_SIM_VBAT_H

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/emul.h>
#include <zephyr/drivers/sensor/battery.h>
#include <zephyr/sys/util.h>

#include <stdbool.h>
#include <stdint.h>

#define SIM_VBAT_NODE	 DT_NODELABEL(vbat)
#define SIM_VBAT_ADC	 DEVICE_DT_GET(DT_IO_CHANNELS_CTLR(SIM_VBAT_NODE))
#define SIM_VBAT_CHANNEL DT_IO_CHANNELS_INPUT(SIM_VBAT_NODE)
#define SIM_CHARGER	 EMUL_DT_GET(DT_ALIAS(charger0))
#define SIM_GAUGE_NODE	 DT_ALIAS(fuel_gauge0)

/* The ETA4662's registers, R00 to R0B */
#define SIM_CHARGER_REGS 12
/* Its ICHG, the fast charge current: 8 mA and 8 mA a step */
#define SIM_CHARGER_REG_ICHG	 0x02
#define SIM_CHARGER_ICHG_MA(reg) (8U * (1U + ((reg) & 0x3fU)))

/*
 * The battery's voltage at percent, in mV, on the gauge's curve, or on the charger on its
 * charging curve if it has one: its 11 points 10 % apart
 */
static inline uint32_t sim_vbat_mv(uint8_t percent, bool charging)
{
	static const int32_t curve[] =
		BATTERY_OCV_TABLE_DT_GET(SIM_GAUGE_NODE, ocv_capacity_table_0);
#if DT_NODE_HAS_PROP(SIM_GAUGE_NODE, ocv_charging_capacity_table_0)
	static const int32_t on[] =
		BATTERY_OCV_TABLE_DT_GET(SIM_GAUGE_NODE, ocv_charging_capacity_table_0);
	const int32_t *c = charging ? on : curve;
#else
	const int32_t *c = curve;

	ARG_UNUSED(charging);
#endif
	unsigned int i = MIN(percent, 100) / 10;

	if (i >= BATTERY_OCV_TABLE_LEN - 1)
		return (uint32_t)(c[BATTERY_OCV_TABLE_LEN - 1] / 1000);
	return (uint32_t)((c[i] + (c[i + 1] - c[i]) * (percent % 10) / 10) / 1000);
}

#endif /* PORTS_SIM_SIM_VBAT_H */
