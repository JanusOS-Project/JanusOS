# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# The window management's test.

cmake_minimum_required(VERSION 3.20.0)
# prj.conf and the board files are shared by every test, in ../common
set(APPLICATION_CONFIG_DIR ${CMAKE_CURRENT_LIST_DIR}/../common)
# On top of them, the flash and littlefs, which mounts /sys as Zephyr starts, as tests/sys has
# them
set(EXTRA_CONF_FILE ${CMAKE_CURRENT_LIST_DIR}/../sys/sys.conf)
# The flash and its partitions, /sys among them, as the firmware has them
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/janus_app_board.cmake)
janus_app_board_overlay(${CMAKE_CURRENT_LIST_DIR}/../../main EXTRA_DTC_OVERLAY_FILE)
# This repository is the Zephyr module with the JanusOS layers; west only knows third_party/
list(APPEND EXTRA_ZEPHYR_MODULES ${CMAKE_CURRENT_LIST_DIR}/../..)
list(APPEND EXTRA_CONF_FILE ${CMAKE_CURRENT_LIST_DIR}/../common/runtime.conf)
# Applications to run, which the firmware has none of
list(APPEND EXTRA_CONF_FILE ${CMAKE_CURRENT_LIST_DIR}/../apps/apps.conf)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(wm_test)

target_sources(app PRIVATE
	main.c
	panel.c
	test_layer.c
	test_no_touch.c
	test_am.c
	test_crown_guard.c
	test_input.c
	test_language.c
	test_need.c
	test_launcher_frames.c
	test_launcher_haptics.c
	test_registry.c
	test_pm.c
	test_root.c
	test_surface.c
	test_close.c
	test_notice.c
	test_moment.c
	test_datemath.c
	test_datetime.c
	test_rows.c
	test_settings.c
	test_preferences.c
	test_phone.c
	test_music.c
	test_visit.c
	test_alert.c
	test_still.c
	test_buckets.c
	test_steps.c
	test_breathe.c
	test_rates.c
	test_heart.c
	sys_page.c
	../common/exit.c
)
# The layers' warnings: the variable is the module's, not seen here
get_property(warnings GLOBAL PROPERTY JANUS_C_WARNINGS)
target_compile_options(app PRIVATE ${warnings})
target_include_directories(app PRIVATE ${CMAKE_CURRENT_LIST_DIR}/../../wm)
target_link_libraries(app PRIVATE janus_wm janus_apps janus_gui janus_screen janus_runtime
                      janus_datacenter janus_osal janus_lvgl)
# The launcher's calls into the data center, through the linker, so that test_launcher_haptics.c
# sees the haptics a turn asks for before any handler takes them, and what the data center
# answered. Every call goes on to the data center unchanged
zephyr_link_libraries(-Wl,--wrap=dc_call)
# The same for the slides, so that test_close.c sees each one asked for and what had been published
# by then; and for the log, so that main.c counts the lines a test watches for
zephyr_link_libraries(-Wl,--wrap=tr_start -Wl,--wrap=osal_vlog)
# And for the step that builds a page and for whether its texts are there, so that
# test_language.c can fail the one and hold the other back
zephyr_link_libraries(-Wl,--wrap=gui_page_step -Wl,--wrap=gui_text_settled)
# And for the clock and the timers, so that test_breathe.c can let minutes pass
zephyr_link_libraries(-Wl,--wrap=osal_time_ms -Wl,--wrap=osal_timer_create
                      -Wl,--wrap=osal_timer_delete)
# The picture a turn of the crown opens, apart from the other groups (testcase.yaml): what the
# launcher gives the compositor, the time a page takes the watch to draw, and a catalog of few
# icons, through the linker
if(TEST_TURN)
	target_compile_definitions(app PRIVATE TEST_TURN)
	target_sources(app PRIVATE test_launcher_turn.c)
	zephyr_link_libraries(-Wl,--wrap=gui_scene_snapshot -Wl,--wrap=gui_scene_move
	                      -Wl,--wrap=gui_scene_remove -Wl,--wrap=lv_obj_redraw
	                      -Wl,--wrap=apps_catalog)
	# A face of the test's own, and one to change to
	janus_sys_files(BASE ${CMAKE_CURRENT_SOURCE_DIR}/sys FILES
		faces/tturn/face.txt
		faces/tturn/face.xml
	)
	janus_sys_files(BASE ${CMAKE_CURRENT_SOURCE_DIR}/../face/sys FILES
		faces/other/face.txt
		faces/other/face.xml
	)
endif()
# The side key and the control center, and the face picker, apart as well: on all of window
# management, with a face
if(TEST_CONTROL)
	target_compile_definitions(app PRIVATE TEST_CONTROL=${TEST_CONTROL})
	target_sources(app PRIVATE test_control.c test_picker.c)
	# So that test_picker.c can have a face take long to build
	zephyr_link_libraries(-Wl,--wrap=gui_face_live_step)
	janus_sys_files(BASE ${CMAKE_CURRENT_SOURCE_DIR}/sys FILES
		faces/tturn/face.txt
		faces/tturn/face.xml
	)
endif()
# An LVGL assertion fails the test
include(${CMAKE_CURRENT_LIST_DIR}/../common/lvgl.cmake)
# The apps' memory, as the firmware has it
get_property(apps GLOBAL PROPERTY janus_apps_memory)
janus_app_memory(app ${apps})

# The test's own /sys, at their paths below sys/
janus_sys_files(BASE ${CMAKE_CURRENT_SOURCE_DIR}/sys FILES
	test/tpm/p1.xml
	test/tpm/p2.xml
	test/tpm/p3.xml
	test/tpm/p4.xml
	system/tsurface/root.xml
	system/tsurface/under.xml
	system/tsurface/detail.xml
	system/tsurface/deeper.xml
	system/needsys/root.xml
	system/needsys/detail.xml
	apps/needapp/main.xml
	apps/needapp/second.xml
)
