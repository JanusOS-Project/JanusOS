// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * OSAL backend for Zephyr: logging. Each module of the layers above osal is a module of Zephyr's
 * logging, registered here with its level, so that its lines read as those of the code that
 * sees Zephyr, and its level can be changed while the program runs as theirs can.
 */
#include "internal.h"

#define OSAL_LOG_BACKEND
#include "osal/log.h"

#include <zephyr/logging/log.h>
#include <zephyr/logging/log_ctrl.h>

#include <stdarg.h>

struct osal_log_module {
	/* What Zephyr's messages take as their source: its filters, with runtime filtering */
	const void *source;
};

#define SOURCE(name)                                                              \
	COND_CODE_1(CONFIG_LOG_RUNTIME_FILTERING, (&LOG_ITEM_DYNAMIC_DATA(name)), \
		    (&Z_LOG_ITEM_CONST_DATA(name)))

#define MODULE(name, level)                   \
	_LOG_MODULE_DATA_CREATE(name, level); \
	const struct osal_log_module osal_log_##name = { .source = SOURCE(name) }

/* No logging, or the layer not built: the module is there for it to link, and logs nothing */
#define NONE(name) const struct osal_log_module osal_log_##name

#if defined(CONFIG_LOG) && defined(CONFIG_JANUS_SERVICES)
MODULE(svc, CONFIG_JANUS_SVC_LOG_LEVEL);
MODULE(svc_power, CONFIG_JANUS_SVC_POWER_LOG_LEVEL);
MODULE(svc_storage, CONFIG_JANUS_SVC_STORAGE_LOG_LEVEL);
MODULE(svc_settings, CONFIG_JANUS_SVC_SETTINGS_LOG_LEVEL);
MODULE(svc_time, CONFIG_JANUS_SVC_TIME_LOG_LEVEL);
MODULE(svc_health, CONFIG_JANUS_SVC_HEALTH_LOG_LEVEL);
MODULE(reboot, CONFIG_JANUS_REBOOT_LOG_LEVEL);
MODULE(weblink, CONFIG_JANUS_WEBLINK_LOG_LEVEL);
#else
NONE(svc);
NONE(svc_power);
NONE(svc_storage);
NONE(svc_settings);
NONE(svc_time);
NONE(svc_health);
NONE(reboot);
NONE(weblink);
#endif

#ifdef CONFIG_LOG
MODULE(dc, CONFIG_JANUS_DC_LOG_LEVEL);
#else
NONE(dc);
#endif

#if defined(CONFIG_LOG) && defined(CONFIG_JANUS_GUI)
MODULE(gui, CONFIG_JANUS_GUI_LOG_LEVEL);
MODULE(wm, CONFIG_JANUS_WM_LOG_LEVEL);
#else
NONE(gui);
NONE(wm);
#endif

#if defined(CONFIG_LOG) && defined(CONFIG_JANUS_COMPANION_HOST)
MODULE(companion, CONFIG_JANUS_COMPANION_LOG_LEVEL);
#else
NONE(companion);
#endif

/*
 * boot/'s own module, registered there (boot/state.c), for the services' confirmation of a trial
 * (services/confirm/), whose lines are the boot record's: weak, so that a program with the boot
 * record's options but not its library links, and logs nothing as it
 */
#if defined(CONFIG_LOG) && defined(CONFIG_JANUS_BOOT)
extern const struct log_source_const_data Z_LOG_ITEM_CONST_DATA(boot) __attribute__((weak));
extern struct log_source_dynamic_data LOG_ITEM_DYNAMIC_DATA(boot) __attribute__((weak));
const struct osal_log_module osal_log_boot = { .source = SOURCE(boot) };
#else
NONE(boot);
#endif

#if defined(CONFIG_LOG) && defined(CONFIG_JANUS_RUNTIME)
MODULE(app, CONFIG_JANUS_APP_LOG_LEVEL);
#else
NONE(app);
#endif

/* JBM's (jbm/), for its layers: its options are the program's, there only in its builds */
#if defined(CONFIG_LOG) && defined(CONFIG_JBM_LOG_LEVEL)
MODULE(jbm, CONFIG_JBM_LOG_LEVEL);
MODULE(jbm_ram, CONFIG_JBM_RAM_LOG_LEVEL);
MODULE(jbm_restore, CONFIG_JBM_RESTORE_LOG_LEVEL);
MODULE(jbm_self, CONFIG_JBM_SELF_LOG_LEVEL);
MODULE(jbm_takeover, CONFIG_JBM_TAKEOVER_LOG_LEVEL);
#else
NONE(jbm);
NONE(jbm_ram);
NONE(jbm_restore);
NONE(jbm_self);
NONE(jbm_takeover);
#endif

void osal_vlog(const struct osal_log_module *module, unsigned int level, const char *fmt,
	       va_list ap)
{
#ifdef CONFIG_LOG
	/* A layer built without its option has no module of Zephyr's */
	if (module->source == NULL)
		return;
	/* What Z_LOG2() checks before it makes a message */
	if (IS_ENABLED(CONFIG_LOG_RUNTIME_FILTERING) &&
	    level > Z_LOG_RUNTIME_FILTER(
			    ((const struct log_source_dynamic_data *)module->source)->filters))
		return;
	z_log_msg_runtime_vcreate(Z_LOG_LOCAL_DOMAIN_ID, module->source, (uint8_t)level, NULL, 0, 0,
				  fmt, ap);
#else
	ARG_UNUSED(module);
	ARG_UNUSED(level);
	ARG_UNUSED(fmt);
	ARG_UNUSED(ap);
#endif
}
