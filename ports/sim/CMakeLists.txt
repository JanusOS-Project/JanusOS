# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# What QEMU runs in JanusOS's firmware, beside its own main/sim/: the parts as the board
# powers on (sim_battery.c), the log lines the debug commands print (sim_log.c), the debug
# commands' interface (sim_cmd.h), and with the services the fake heart rate sensor they read.

target_sources(app PRIVATE sim_battery.c sim_log.c)
if(CONFIG_JANUS_SERVICES)
    target_sources(app PRIVATE ${janus_root}/drivers/sensor/sim_health.c)
endif()
target_include_directories(app PRIVATE .)
target_link_libraries(app PRIVATE janus_drivers janus_logram)
