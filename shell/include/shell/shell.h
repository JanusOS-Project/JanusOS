/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 */

/**
 * @file
 * @brief A development build's command line on the web page's link.
 *
 * Zephyr's shell, through its dummy backend: each line the page sends is run as it comes, on
 * the link's thread, and what it printed sent back (dfu/shell.c). Its commands are
 * Zephyr's (devmem, i2c, gpio, device) and this directory's: lcd, the panel's registers; level,
 * a module's log level; mem, how the memory is used; and reset.
 */
#ifndef JANUS_SHELL_SHELL_H
#define JANUS_SHELL_SHELL_H

#include "dfu/dfu.h"

#ifdef CONFIG_JANUS_SHELL

/**
 * @brief The shell, for dfu_shell_set().
 *
 * @return The shell, NULL in a build without one.
 */
const struct dfu_shell *janus_shell(void);

#else

static inline const struct dfu_shell *janus_shell(void)
{
	return NULL;
}

#endif /* CONFIG_JANUS_SHELL */

#endif /* JANUS_SHELL_SHELL_H */
