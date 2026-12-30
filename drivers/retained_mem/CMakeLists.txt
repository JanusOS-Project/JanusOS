# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# The retained memory drivers: the SF32LB52x's RTC backup registers, and QEMU's file.

if(CONFIG_RETAINED_MEM_SF32LB_RTC_BACKUP)
    zephyr_library_named(janus_retained_mem_sf32lb_rtc_backup)
    zephyr_library_sources(retained_mem_sf32lb_rtc_backup.c)
endif()

if(CONFIG_RETAINED_MEM_SIM)
    zephyr_library_named(janus_retained_mem_sim)
    zephyr_library_sources(retained_mem_sim.c)
endif()
