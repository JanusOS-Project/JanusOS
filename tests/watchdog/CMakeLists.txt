# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Build the supervisor deadline contract tests.

cmake_minimum_required(VERSION 3.20.0)
set(APPLICATION_CONFIG_DIR ${CMAKE_CURRENT_LIST_DIR}/../common)
list(APPEND EXTRA_ZEPHYR_MODULES ${CMAKE_CURRENT_LIST_DIR}/../..)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(watchdog_test)
target_sources(app PRIVATE ../common/exit.c)
target_link_libraries(app PRIVATE janus_osal)
if(CONFIG_WDOG_CMSDK_APB)
    target_sources(app PRIVATE reset.c)
else()
    target_sources(app PRIVATE main.c)
    if(CONFIG_JANUS_WDT_IDLE_TIMEOUT_MS)
        target_sources(app PRIVATE device.c)
    endif()
endif()
