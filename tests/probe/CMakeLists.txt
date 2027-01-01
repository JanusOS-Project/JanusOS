# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# The commands for a watch whose display nobody knows (main/ram_probe.c), on a bus and a panel made
# by the test. What they read of the SoC's registers (ports/ram_probe_sf32lb52.c) is not in it.

cmake_minimum_required(VERSION 3.20.0)
set(APPLICATION_CONFIG_DIR ${CMAKE_CURRENT_LIST_DIR}/../common)
set(EXTRA_DTC_OVERLAY_FILE ${CMAKE_CURRENT_LIST_DIR}/probe.overlay)
# The I2C driver test's pins
list(APPEND DTS_ROOT ${CMAKE_CURRENT_LIST_DIR}/../i2c_sf32lb)
list(APPEND EXTRA_ZEPHYR_MODULES ${CMAKE_CURRENT_LIST_DIR}/../..)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(probe_test)
# The drivers themselves and not CONFIG_DISPLAY, for which Zephyr has QEMU open a window
set(root ${CMAKE_CURRENT_LIST_DIR}/../..)
target_sources(app PRIVATE
	main.c
	../common/exit.c
	${root}/main/ram_probe.c
	${root}/drivers/display/display_ili8688f.c
	${root}/drivers/display/display_ft2308.c
)
get_property(warnings GLOBAL PROPERTY JANUS_C_WARNINGS)
set_source_files_properties(${root}/main/ram_probe.c PROPERTIES COMPILE_OPTIONS "${warnings}")
target_include_directories(app PRIVATE ${root}/main ${root}/drivers/include ${root}/power/include)
target_compile_definitions(app PRIVATE CONFIG_DISPLAY_LOG_LEVEL=3 CONFIG_DISPLAY_INIT_PRIORITY=85)
target_link_libraries(app PRIVATE janus_shell janus_osal janus_trace)
