// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The watch, as JBM finds it on QEMU: on its charger at boot, as a watch being
 * installed is; the tests that need it off say so.
 */
#include "janus/drivers/emul_eta4662.h"
#include "sim_vbat.h"

#include <zephyr/drivers/adc/adc_emul.h>
#include <zephyr/init.h>

/* After sim_battery.c has set the battery up, before the charger's driver reads the chip */
static int on_charger(void)
{
	emul_eta4662_input(SIM_CHARGER, true, EMUL_ETA4662_CHARGING);
	return adc_emul_const_raw_value_set(SIM_VBAT_ADC, SIM_VBAT_CHANNEL, sim_vbat_mv(86, true));
}

SYS_INIT(on_charger, POST_KERNEL, 56);
