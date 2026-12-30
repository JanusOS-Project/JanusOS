# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Build the retained fault contract tests, and with TEST_RETAINED those of the RAM itself.

cmake_minimum_required(VERSION 3.20.0)
set(APPLICATION_CONFIG_DIR ${CMAKE_CURRENT_LIST_DIR}/../common)
list(APPEND EXTRA_ZEPHYR_MODULES ${CMAKE_CURRENT_LIST_DIR}/../..)
if(TEST_RETAINED)
    list(APPEND DTC_OVERLAY_FILE ${CMAKE_CURRENT_LIST_DIR}/../support/log_ram.overlay)
endif()
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(logram_test)
if(TEST_RETAINED)
    target_sources(app PRIVATE retained.c ../common/check.c ../common/exit.c)
    target_link_libraries(app PRIVATE janus_logram)
else()
    target_sources(app PRIVATE main.c ../common/exit.c)
endif()
