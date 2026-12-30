# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# The charger drivers: the ETA4662, and its emulation for the simulator.

if(CONFIG_CHARGER_ETA4662)
    zephyr_library_named(janus_charger_eta4662)
    zephyr_library_sources(charger_eta4662.c)
    zephyr_library_sources_ifdef(CONFIG_EMUL_ETA4662 emul_eta4662.c)
    zephyr_library_include_directories(../include)
endif()
