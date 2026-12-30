# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# The MSPI drivers: the SF32LB52x's LCDC as an MSPI controller.

if(CONFIG_MSPI_SF32LB_LCDC)
    zephyr_library_named(janus_mspi_sf32lb_lcdc)
    zephyr_library_sources(mspi_sf32lb_lcdc.c)
endif()
