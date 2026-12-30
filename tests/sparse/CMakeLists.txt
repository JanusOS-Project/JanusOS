# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# /sys in pages (jbm/jobs/install/sparse.c) on its own, on a flash in RAM.

cmake_minimum_required(VERSION 3.20.0)
set(APPLICATION_CONFIG_DIR ${CMAKE_CURRENT_LIST_DIR}/../common)
list(APPEND EXTRA_ZEPHYR_MODULES ${CMAKE_CURRENT_LIST_DIR}/../..)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(sparse_test)

target_sources(app PRIVATE main.c ../common/exit.c ../../jbm/jobs/install/sparse.c
                           ../../jbm/guard/bytes.c)
target_include_directories(app PRIVATE ../../jbm/jobs/install ../../jbm/guard/include)
# The layers' warnings: the variable is the module's, not seen here
get_property(warnings GLOBAL PROPERTY JANUS_C_WARNINGS)
target_compile_options(app PRIVATE ${warnings})
