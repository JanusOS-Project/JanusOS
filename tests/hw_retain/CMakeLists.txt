# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# What a reset keeps on the watch, tried on it, loaded from RAM (tools/ramboot): the log RAM's
# SRAM and an RTC backup register, across a reset and a watchdog's (main.c):
# west build -b hk10promax/sf32lb525uc6 tests/hw_retain

cmake_minimum_required(VERSION 3.20.0)
# This repository is the Zephyr module with the JanusOS layers; west only knows third_party/
list(APPEND EXTRA_ZEPHYR_MODULES ${CMAKE_CURRENT_LIST_DIR}/../..)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(hw_retain_test)

target_sources(app PRIVATE main.c)
# The layers' warnings: the variable is the module's, not seen here
get_property(warnings GLOBAL PROPERTY JANUS_C_WARNINGS)
target_compile_options(app PRIVATE ${warnings})
