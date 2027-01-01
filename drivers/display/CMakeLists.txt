# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# The display drivers: the HK10's AMOLED panels' driver ICs on MSPI.

if(CONFIG_DISPLAY_ILI8688F)
    zephyr_library_named(janus_display_ili8688f)
    zephyr_library_sources(display_ili8688f.c)
    zephyr_library_link_libraries(janus_trace)
    zephyr_library_include_directories(../include)
endif()

if(CONFIG_DISPLAY_FT2308)
    zephyr_library_named(janus_display_ft2308)
    zephyr_library_sources(display_ft2308.c)
    zephyr_library_include_directories(../include)
endif()

if(CONFIG_DISPLAY_SH8603)
    zephyr_library_named(janus_display_sh8603)
    zephyr_library_sources(display_sh8603.c)
    zephyr_library_link_libraries(janus_trace)
    zephyr_library_include_directories(../include)
endif()
