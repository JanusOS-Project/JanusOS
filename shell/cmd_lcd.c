// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * "lcd": the panel ICs over the LCDC, as they are (janus/drivers/panel_raw.h), for a screen that
 * does not come up: their drivers started, their IDs read, any register read or written.
 *
 *   lcd init                     start the panels' drivers (zephyr,deferred-init), say how each did
 *   lcd id                       each panel's ID, registers 0xda, 0xdb, 0xdc
 *   lcd read PANEL ADDR [N]      N bytes (1) of the register at ADDR, as panel_raw.h has it
 *   lcd write PANEL ADDR [BYTE...]
 *
 * PANEL is ili8688f, ft2308 or sh8603, as the board has them.
 */
#include "janus/drivers/panel_raw.h"

#include <zephyr/device.h>
#include <zephyr/shell/shell.h>

#include <stdlib.h>
#include <string.h>

#define MAX_BYTES 32

typedef int (*raw_fn)(const struct device *dev, bool read, uint32_t addr, uint8_t *buf, size_t len);

static const struct {
	const char *name;
	const struct device *dev;
	raw_fn raw;
} s_panels[] = {
#if DT_HAS_COMPAT_STATUS_OKAY(ilitek_ili8688f)
	{ "ili8688f", DEVICE_DT_GET_ANY(ilitek_ili8688f), ili8688f_raw },
#endif
#if DT_HAS_COMPAT_STATUS_OKAY(focaltech_ft2308)
	{ "ft2308", DEVICE_DT_GET_ANY(focaltech_ft2308), ft2308_raw },
#endif
#if DT_HAS_COMPAT_STATUS_OKAY(sinowealth_sh8603)
	{ "sh8603", DEVICE_DT_GET_ANY(sinowealth_sh8603), sh8603_raw },
#endif
};

static int panel(const struct shell *sh, const char *name)
{
	for (size_t i = 0; i < ARRAY_SIZE(s_panels); i++)
		if (!strcmp(s_panels[i].name, name))
			return (int)i;
	shell_error(sh, "no panel %s", name);
	return -1;
}

static int cmd_init(const struct shell *sh, size_t argc, char **argv)
{
	ARG_UNUSED(argc);
	ARG_UNUSED(argv);
	for (size_t i = 0; i < ARRAY_SIZE(s_panels); i++) {
		int rc = device_init(s_panels[i].dev);

		shell_print(sh, "%s: %s (%d)", s_panels[i].name,
			    device_is_ready(s_panels[i].dev) ? "ready" : "not ready", rc);
	}
	return 0;
}

static int cmd_id(const struct shell *sh, size_t argc, char **argv)
{
	ARG_UNUSED(argc);
	ARG_UNUSED(argv);
	for (size_t i = 0; i < ARRAY_SIZE(s_panels); i++) {
		uint8_t id[3];
		int rc = 0;

		for (size_t k = 0; rc == 0 && k < ARRAY_SIZE(id); k++)
			rc = s_panels[i].raw(s_panels[i].dev, true, 0xda00 + (k << 8), &id[k], 1);
		if (rc)
			shell_print(sh, "%s: no ID (%d)", s_panels[i].name, rc);
		else
			shell_print(sh, "%s: ID %02x %02x %02x", s_panels[i].name, id[0], id[1],
				    id[2]);
	}
	return 0;
}

static int cmd_read(const struct shell *sh, size_t argc, char **argv)
{
	uint8_t buf[MAX_BYTES];
	int p = panel(sh, argv[1]);
	size_t n = argc > 3 ? strtoul(argv[3], NULL, 0) : 1;
	int rc;

	if (p < 0)
		return -EINVAL;
	if (n == 0 || n > sizeof(buf)) {
		shell_error(sh, "1 to %u bytes", MAX_BYTES);
		return -EINVAL;
	}
	rc = s_panels[p].raw(s_panels[p].dev, true, strtoul(argv[2], NULL, 0), buf, n);
	if (rc) {
		shell_error(sh, "read failed (%d)", rc);
		return rc;
	}
	shell_hexdump(sh, buf, n);
	return 0;
}

static int cmd_write(const struct shell *sh, size_t argc, char **argv)
{
	uint8_t buf[MAX_BYTES];
	int p = panel(sh, argv[1]);
	size_t n = argc - 3;
	int rc;

	if (p < 0)
		return -EINVAL;
	if (n > sizeof(buf)) {
		shell_error(sh, "%u bytes at most", MAX_BYTES);
		return -EINVAL;
	}
	for (size_t i = 0; i < n; i++)
		buf[i] = (uint8_t)strtoul(argv[3 + i], NULL, 0);
	rc = s_panels[p].raw(s_panels[p].dev, false, strtoul(argv[2], NULL, 0), buf, n);
	if (rc) {
		shell_error(sh, "write failed (%d)", rc);
		return rc;
	}
	shell_print(sh, "%u bytes written", (unsigned int)n);
	return 0;
}

SHELL_STATIC_SUBCMD_SET_CREATE(
	lcd_cmds, SHELL_CMD(init, NULL, "Start the panels' drivers", cmd_init),
	SHELL_CMD(id, NULL, "Each panel's ID", cmd_id),
	SHELL_CMD_ARG(read, NULL, "PANEL ADDR [N]: a register's bytes", cmd_read, 3, 1),
	SHELL_CMD_ARG(write, NULL, "PANEL ADDR [BYTE...]: bytes to a register", cmd_write, 3,
		      MAX_BYTES),
	SHELL_SUBCMD_SET_END);

SHELL_CMD_REGISTER(lcd, &lcd_cmds, "The panel ICs over the LCDC", NULL);
