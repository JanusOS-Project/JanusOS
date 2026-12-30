# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# The test of text: its format, language packs, templates and filters, line breaking and emoji.

cmake_minimum_required(VERSION 3.20.0)
# prj.conf and the board files are shared by every test, in ../common
set(APPLICATION_CONFIG_DIR ${CMAKE_CURRENT_LIST_DIR}/../common)
# On top of them, the flash and littlefs, which mounts /sys as Zephyr starts, as tests/sys has
# them: the language packs are read from it
set(EXTRA_CONF_FILE ${CMAKE_CURRENT_LIST_DIR}/../sys/sys.conf)
# The flash and its partitions, /sys among them, as the firmware has them
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/janus_app_board.cmake)
janus_app_board_overlay(${CMAKE_CURRENT_LIST_DIR}/../../main EXTRA_DTC_OVERLAY_FILE)
# This repository is the Zephyr module with the JanusOS layers; west only knows third_party/
list(APPEND EXTRA_ZEPHYR_MODULES ${CMAKE_CURRENT_LIST_DIR}/../..)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(text_test)

target_sources(app PRIVATE
	main.c
	test_format.c
	test_lang.c
	test_tpl.c
	test_packs.c
	test_break.c
	test_emoji.c
	../common/check.c
	../common/exit.c
)
# The layers' warnings: the variable is the module's, not seen here
get_property(warnings GLOBAL PROPERTY JANUS_C_WARNINGS)
target_compile_options(app PRIVATE ${warnings})
target_link_libraries(app PRIVATE janus_gui janus_datacenter janus_osal janus_lvgl)
# An LVGL assertion fails the test
include(${CMAKE_CURRENT_LIST_DIR}/../common/lvgl.cmake)
# gui/text is private to the gui; its parts are tested on their own here
target_include_directories(app PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../gui)

# A watch face's language packs, for the lookup order, and a pack with a broken line; the
# system's are on /sys as the firmware has them (assets/)
janus_sys_files(BASE ${CMAKE_CURRENT_SOURCE_DIR}/sys FILES
	test/face/lang/en.txt
	test/face/lang/zh.txt
	test/bad.txt
)
