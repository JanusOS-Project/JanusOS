# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Build the panels' drivers and the screen on a simulated bus. TEST_SH8603=1 for the SH8603, which
# is never on a board with the other two.

cmake_minimum_required(VERSION 3.20.0)
set(APPLICATION_CONFIG_DIR ${CMAKE_CURRENT_LIST_DIR}/../common)
if(TEST_SH8603)
    set(EXTRA_DTC_OVERLAY_FILE ${CMAKE_CURRENT_LIST_DIR}/sh8603.overlay)
else()
    set(EXTRA_DTC_OVERLAY_FILE ${CMAKE_CURRENT_LIST_DIR}/panel.overlay)
endif()
list(APPEND EXTRA_ZEPHYR_MODULES ${CMAKE_CURRENT_LIST_DIR}/../..)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(panel_test)
# The drivers themselves and not CONFIG_DISPLAY, for which Zephyr has QEMU open a window
set(drivers ${CMAKE_CURRENT_LIST_DIR}/../../drivers)
target_sources(app PRIVATE
	main.c
	../common/exit.c
)
if(TEST_SH8603)
	target_sources(app PRIVATE sh8603.c ${drivers}/display/display_sh8603.c)
	target_compile_definitions(app PRIVATE TEST_SH8603)
else()
	target_sources(app PRIVATE ${drivers}/display/display_ili8688f.c
		       ${drivers}/display/display_ft2308.c)
endif()
target_include_directories(app PRIVATE ${drivers}/include)
target_compile_definitions(app PRIVATE CONFIG_DISPLAY_LOG_LEVEL=3 CONFIG_DISPLAY_INIT_PRIORITY=85)
target_link_libraries(app PRIVATE janus_screen janus_osal janus_lvgl janus_trace)
