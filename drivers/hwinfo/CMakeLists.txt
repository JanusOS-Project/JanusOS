# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# The hwinfo driver of the SF32LB52x: why it started.

if(CONFIG_HWINFO_SF32LB)
    zephyr_library_named(janus_hwinfo_sf32lb)
    zephyr_library_sources(hwinfo_sf32lb.c)
endif()
