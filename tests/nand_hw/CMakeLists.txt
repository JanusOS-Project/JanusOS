# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# The NAND's writes tried on the watch itself, in its test area, loaded from RAM
# (tools/ramboot): west build -b hk10promax/sf32lb525uc6 tests/nand_hw. It writes the test area
# only when the host answers its question "write" (tools/ramboot/run.sh --write)

cmake_minimum_required(VERSION 3.20.0)
# The flash and its partitions, as the firmware has them, without its file systems
set(EXTRA_DTC_OVERLAY_FILE ${CMAKE_CURRENT_LIST_DIR}/app.overlay)
# This repository is the Zephyr module with the JanusOS layers; west only knows third_party/
list(APPEND EXTRA_ZEPHYR_MODULES ${CMAKE_CURRENT_LIST_DIR}/../..)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(nand_hw_test)

target_sources(app PRIVATE main.c ../../tools/common/ask_write.c)
target_include_directories(app PRIVATE ../../tools/common)
# The layers' warnings: the variable is the module's, not seen here
get_property(warnings GLOBAL PROPERTY JANUS_C_WARNINGS)
target_compile_options(app PRIVATE ${warnings})
target_link_libraries(app PRIVATE janus_boot janus_drivers)
