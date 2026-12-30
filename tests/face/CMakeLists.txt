# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# The watch face engine's test.

cmake_minimum_required(VERSION 3.20.0)
# prj.conf and the board files are shared by every test, in ../common
set(APPLICATION_CONFIG_DIR ${CMAKE_CURRENT_LIST_DIR}/../common)
# On top of them, the flash and littlefs, which mounts /sys as Zephyr starts, as tests/sys has
# them
set(EXTRA_CONF_FILE ${CMAKE_CURRENT_LIST_DIR}/../sys/sys.conf)
# The stored tests (testcase.yaml): the services and their storage too, as tests/services has them
if(TEST_FACE_STORED)
	list(APPEND EXTRA_CONF_FILE ${CMAKE_CURRENT_LIST_DIR}/../services/services.conf)
endif()
# The flash and its partitions, /sys among them, as the firmware has them
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/janus_app_board.cmake)
janus_app_board_overlay(${CMAKE_CURRENT_LIST_DIR}/../../main EXTRA_DTC_OVERLAY_FILE)
# This repository is the Zephyr module with the JanusOS layers; west only knows third_party/
list(APPEND EXTRA_ZEPHYR_MODULES ${CMAKE_CURRENT_LIST_DIR}/../..)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(face_test)

target_sources(app PRIVATE
	main.c
	test_face.c
	../common/exit.c
)
# The layers' warnings: the variable is the module's, not seen here
get_property(warnings GLOBAL PROPERTY JANUS_C_WARNINGS)
target_compile_options(app PRIVATE ${warnings})
target_link_libraries(app PRIVATE janus_gui_watchface janus_gui janus_datacenter janus_osal janus_lvgl)
# An LVGL assertion fails the test
include(${CMAKE_CURRENT_LIST_DIR}/../common/lvgl.cmake)
# The engine's elements are checked on their own, which only its private headers show
target_include_directories(app PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../gui)
# The stored tests fill the storage themselves, and their wrappers fail the flash's writes, count
# the engine's posts and its "waits to be saved" lines (test_stored.c)
if(TEST_FACE_STORED)
	target_compile_definitions(app PRIVATE TEST_FACE_STORED)
	target_sources(app PRIVATE test_stored.c)
	target_link_libraries(app PRIVATE janus_storage)
	target_include_directories(app PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../../services)
	foreach(fn sto_be_save sto_kv_post osal_vlog)
		zephyr_link_libraries(-Wl,--wrap=${fn})
	endforeach()
endif()

# The test's own faces, in /sys/faces/ as the firmware's are: a default face (testcase.yaml
# makes it the default), another to switch to, and faces that do not load or build
janus_sys_files(BASE ${CMAKE_CURRENT_SOURCE_DIR}/sys FILES
	faces/tdefault/face.txt
	faces/tdefault/face.xml
	faces/other/face.txt
	faces/other/face.xml
	faces/broken_xml/face.txt
	faces/broken_xml/face.xml
	faces/no_txt/face.xml
	faces/bad_txt/face.txt
	faces/bad_txt/face.xml
	faces/broken_build/face.txt
	faces/broken_build/face.xml
)
