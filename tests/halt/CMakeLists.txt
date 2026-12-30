# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# The halt test, built once for each case: CONFIG_JANUS_TEST_HALT_IN_KERNEL (Kconfig) for the
# fault in kernel mode.

cmake_minimum_required(VERSION 3.20.0)
# prj.conf and the board files are shared by every test, in ../common
set(APPLICATION_CONFIG_DIR ${CMAKE_CURRENT_LIST_DIR}/../common)
# On top of them, the test's own system call
set(EXTRA_CONF_FILE ${CMAKE_CURRENT_LIST_DIR}/halt.conf)
# This repository is the Zephyr module with the JanusOS layers; west only knows third_party/
list(APPEND EXTRA_ZEPHYR_MODULES ${CMAKE_CURRENT_LIST_DIR}/../..)
list(APPEND EXTRA_CONF_FILE ${CMAKE_CURRENT_LIST_DIR}/../common/runtime.conf)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(halt_test)

target_sources(app PRIVATE
    main.c
    ../common/exit.c
)
# The layers' warnings: the variable is the module's, not seen here
get_property(warnings GLOBAL PROPERTY JANUS_C_WARNINGS)
target_compile_options(app PRIVATE ${warnings})
target_link_libraries(app PRIVATE janus_runtime janus_osal)
