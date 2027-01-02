# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# The test of the heart rate's pulse module (services/health/pulse.c), without the service and the
# sensor around it. tests/scripts/test_pulse.py runs the same cases on the host.

cmake_minimum_required(VERSION 3.20.0)
# prj.conf and the board files are shared by every test, in ../common
set(APPLICATION_CONFIG_DIR ${CMAKE_CURRENT_LIST_DIR}/../common)
# This repository is the Zephyr module with the JanusOS layers; west only knows third_party/
list(APPEND EXTRA_ZEPHYR_MODULES ${CMAKE_CURRENT_LIST_DIR}/../..)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(pulse_test)

# The module, the wearers made for it and the cases see no Zephyr and no other service: an
# include of one fails here
set(services ${CMAKE_CURRENT_SOURCE_DIR}/../../services)
add_library(pulse_module_test STATIC
	cases.c
	made.c
	${services}/health/pulse.c
)
# As services/ builds it
set_source_files_properties(${services}/health/pulse.c PROPERTIES COMPILE_OPTIONS -O2)
target_include_directories(pulse_module_test PUBLIC ${services})
add_dependencies(pulse_module_test zephyr_generated_headers)
target_link_libraries(pulse_module_test PRIVATE janus_os_flags)

target_sources(app PRIVATE main.c ../common/check.c ../common/exit.c)
target_link_libraries(app PRIVATE pulse_module_test)
