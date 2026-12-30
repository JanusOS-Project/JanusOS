# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Memory controllers.

if(CONFIG_MEMC_SF32LB_PSRAM)
    zephyr_library_named(janus_memc_sf32lb_psram)
    zephyr_library_sources(memc_sf32lb_psram.c)
endif()

if(CONFIG_SF32LB52X_DEEP_SLEEP AND CONFIG_DT_HAS_SIFLI_SF32LB_MPI_PSRAM_ENABLED)
    zephyr_library_named(janus_memc_retention)
    zephyr_library_sources(sf32lb_retention.c)
endif()
