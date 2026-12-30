# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# The GPIO crown driver and the port's wake buttons, on the simulated GPIO port: the driver from
# drivers/, ports/wake_buttons.c built in, and nothing of a board's own port.

cmake_minimum_required(VERSION 3.20.0)
# prj.conf and the board files are shared by every test, in ../common
set(APPLICATION_CONFIG_DIR ${CMAKE_CURRENT_LIST_DIR}/../common)
set(EXTRA_CONF_FILE ${CMAKE_CURRENT_LIST_DIR}/crown.conf)
set(EXTRA_DTC_OVERLAY_FILE ${CMAKE_CURRENT_LIST_DIR}/crown.overlay)
# This repository is the Zephyr module with the JanusOS layers; west only knows third_party/
list(APPEND EXTRA_ZEPHYR_MODULES ${CMAKE_CURRENT_LIST_DIR}/../..)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(crown_test)

target_sources(app PRIVATE main.c ../common/exit.c ../../ports/wake_buttons.c)
target_link_libraries(app PRIVATE janus_drivers)
# The layers' warnings: the variable is the module's, not seen here
get_property(warnings GLOBAL PROPERTY JANUS_C_WARNINGS)
target_compile_options(app PRIVATE ${warnings})
