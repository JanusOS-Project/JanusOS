# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# nandrestore: the whole chip put back as a backup of it has it, over the serial line, for
# development (main.c, nandrestore.py). On the watch it is loaded into the PSRAM over the debug
# UART (tools/ramboot/):
#
#   west build -b hk10promax/sf32lb525uc6 -d build/nandrestore tools/nandrestore
#
# It writes only the blocks nandrestore.py sends it, which it does with --write only.

cmake_minimum_required(VERSION 3.20.0)

set(EXTRA_DTC_OVERLAY_FILE ${CMAKE_CURRENT_LIST_DIR}/watch.overlay)
list(APPEND EXTRA_ZEPHYR_MODULES ${CMAKE_CURRENT_LIST_DIR}/../..)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(nandrestore)

target_sources(app PRIVATE main.c ../../tests/common/exit.c)
# The layers' warnings: the variable is the module's, not seen here
get_property(warnings GLOBAL PROPERTY JANUS_C_WARNINGS)
target_compile_options(app PRIVATE ${warnings})
target_link_libraries(app PRIVATE janus_drivers)
