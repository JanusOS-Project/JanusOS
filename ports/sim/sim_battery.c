// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The simulator's battery and charger: the charge the board powers on with, set before the
 * charger's driver reads its emulator, and the commands "battery" and "charger", JanusOS's and
 * JBM's (sim_cmd.h).
 */
#if defined(CONFIG_ADC_EMUL) && defined(CONFIG_EMUL_ETA4662)
#include "janus/drivers/emul_eta4662.h"
#include "sim_cmd.h"
#include "sim_vbat.h"

#include <zephyr/drivers/adc/adc_emul.h>
#include <zephyr/init.h>

#include <string.h>

/* The charge at power-on, off the charger */
#define BOOT_PERCENT 86

static unsigned int s_percent = BOOT_PERCENT;

static int voltage_set(unsigned int percent, bool on)
{
	s_percent = percent;
	return adc_emul_const_raw_value_set(SIM_VBAT_ADC, SIM_VBAT_CHANNEL,
					    sim_vbat_mv((uint8_t)percent, on));
}

/* After the emulated bus has brought the chip up, before the charger's driver reads it */
static int parts_init(void)
{
	emul_eta4662_input(SIM_CHARGER, false, EMUL_ETA4662_CHARGING);
	return voltage_set(BOOT_PERCENT, false);
}

#define INIT_PRIORITY 55
BUILD_ASSERT(CONFIG_I2C_INIT_PRIORITY < INIT_PRIORITY &&
		     INIT_PRIORITY < CONFIG_CHARGER_ETA4662_INIT_PRIORITY,
	     "the battery is set up between the emulated bus and the charger's driver");
SYS_INIT(parts_init, POST_KERNEL, INIT_PRIORITY);

/* What the command says of the charger: 0 and *on and *state, or -1 */
static int charger_word(const char *word, bool *on, enum emul_eta4662_charge *state)
{
	*on = strcmp(word, "off") != 0;
	*state = strcmp(word, "full") ? EMUL_ETA4662_CHARGING : EMUL_ETA4662_DONE;
	return !*on || !strcmp(word, "full") || !strcmp(word, "charging") ? 0 : -1;
}

int sim_cmd_battery(const char *args)
{
	enum emul_eta4662_charge state = emul_eta4662_charge(SIM_CHARGER);
	bool on = emul_eta4662_has_input(SIM_CHARGER);
	char how[16] = "off";
	unsigned int pct;

	if (sscanf(args, "%u %15s", &pct, how) < 1 || pct > 100) {
		sim_echo_error("battery: expected PCT (0 to 100) [charging|full|keep]\n");
		return -1;
	}
	if (!strcmp(how, "keep")) {
		/* One that is not full any more is charged */
		if (pct < 100)
			state = EMUL_ETA4662_CHARGING;
	} else if (charger_word(how, &on, &state) != 0) {
		sim_echo_error("battery: '%s' is not charging, full or keep\n", how);
		return -1;
	}
	(void)voltage_set(pct, on);
	emul_eta4662_input(SIM_CHARGER, on, state);
	return 0;
}

/* The chip's registers, and how often it was written to: for a test that it is left alone */
static void charger_regs(void)
{
	char regs[SIM_CHARGER_REGS * 3 + 1];

	for (uint8_t i = 0; i < SIM_CHARGER_REGS; i++)
		(void)snprintf(&regs[i * 3], 4, " %02x", emul_eta4662_get(SIM_CHARGER, i));
	sim_echo("charger: regs%s, %d writes\n", regs, emul_eta4662_writes(SIM_CHARGER));
}

int sim_cmd_charger(const char *args)
{
	enum emul_eta4662_charge state;
	bool on;

	if (*args == '\0') {
		sim_echo("charger: %s, %u mA\n",
			 emul_eta4662_has_input(SIM_CHARGER) ? "plugged in" : "unplugged",
			 SIM_CHARGER_ICHG_MA(emul_eta4662_get(SIM_CHARGER, SIM_CHARGER_REG_ICHG)));
		return 0;
	}
	if (!strcmp(args, "regs")) {
		charger_regs();
		return 0;
	}
	if (charger_word(args, &on, &state) != 0) {
		sim_echo_error("charger: expected nothing, regs, off, charging or full\n");
		return -1;
	}
	(void)voltage_set(state == EMUL_ETA4662_DONE ? 100 : s_percent, on);
	emul_eta4662_input(SIM_CHARGER, on, state);
	return 0;
}
#endif
