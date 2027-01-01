# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# The JanusOS firmware, the same for every board. What differs on a board is in its port,
# ports/<board>/, named after the board without its qualifiers:
#
#   west build -b mps2/an521/cpu0/janus -d build/qemu main
#
# What JanusOS puts on a board, its file systems and its options there, is in boards/<board>.overlay
# and .conf, which Zephyr finds by itself; a board's variant without files of its own goes on them
# (cmake/janus_app_board.cmake). A port has CMakeLists.txt, for its sources and tests,
# and C files overriding the defaults in port_default.c (see ports/port.h).

cmake_minimum_required(VERSION 3.20.0)

set(janus_root ${CMAKE_CURRENT_LIST_DIR}/..)
string(REGEX REPLACE "[/@].*" "" janus_port "${BOARD}")
set(janus_port_dir ${janus_root}/ports/${janus_port})
set(janus_board_cmake_check ${CMAKE_CURRENT_LIST_DIR}/boards/${janus_port}.cmake)
if(NOT janus_port OR (NOT IS_DIRECTORY ${janus_port_dir} AND NOT EXISTS ${janus_board_cmake_check}))
    message(FATAL_ERROR "JanusOS does not support board '${BOARD}' yet: "
                        "there is no ports/${janus_port}/ or main/boards/${janus_port}.cmake")
endif()
# LVGL's memory, fonts and caches, which tests/app takes too
set(janus_conf ${CMAKE_CURRENT_LIST_DIR}/lvgl.conf)
# The board's own files, when its variant has none and Zephyr finds none of its names
include(${janus_root}/cmake/janus_app_board.cmake)
janus_app_board_extra(${CMAKE_CURRENT_LIST_DIR} conf janus_board_conf)
janus_app_board_extra(${CMAKE_CURRENT_LIST_DIR} overlay janus_board_overlay)
if(janus_board_conf)
    list(APPEND janus_conf ${janus_board_conf})
endif()
# Before the command line's, as Zephyr puts a board's own: a fragment given there has the last
# word, as companion.conf, which turns on what the board's leaves out
set(EXTRA_CONF_FILE ${janus_conf} ${EXTRA_CONF_FILE})
set(janus_overlay ${janus_board_overlay})

# JanusOS to load into RAM through JBM: /user in RAM, the flash never written, a Bluetooth address
# of its own (docs/development/ram-image.md). Its overlay follows the board's fstab and goes before
# the command line's, where a recorder opens its blocks (main/record.overlay). Its options come after
# all others: what they promise is not to be taken back. CONFIG_JANUS_RAM_IMAGE says it to the code
option(JANUS_RAM_IMAGE "Build JanusOS to run from RAM, without ever writing the flash" OFF)
if(JANUS_RAM_IMAGE)
    list(APPEND janus_overlay ${CMAKE_CURRENT_LIST_DIR}/ram_image.overlay)
    list(APPEND EXTRA_CONF_FILE ${CMAKE_CURRENT_LIST_DIR}/ram_image.conf)
endif()
set(EXTRA_DTC_OVERLAY_FILE ${janus_overlay} ${EXTRA_DTC_OVERLAY_FILE})
# The watch motor timing test (docs/architecture/input.md, "Watch timing test"), for the
# RAM image of the HK10 Pro Max+ only; the checks follow once the configuration is known
option(JANUS_TEST_RAM_HAPTICS "Time the launcher's haptics and probe haptics/play on the watch" OFF)
# A watch test that is a table of steps (tests/support/watch_steps.h), for the same image: the
# name of its table, tests/support/steps/<name>.c, such as crown_pages, the page crown test of
# docs/architecture/input.md; empty for none. It wraps the calls the motor timing test wraps, so
# an image holds one of the two
set(JANUS_TEST_RAM_STEPS "" CACHE STRING
    "The watch test to run on the watch: the name of its table, tests/support/steps/<name>.c")
if(NOT JANUS_TEST_RAM_STEPS STREQUAL "")
    set(steps_dir ${janus_root}/tests/support/steps)
    if(NOT JANUS_TEST_RAM_STEPS MATCHES "^[a-z0-9_]+$"
       OR NOT EXISTS ${steps_dir}/${JANUS_TEST_RAM_STEPS}.c)
        file(GLOB steps_tables RELATIVE ${steps_dir} ${steps_dir}/*.c)
        list(TRANSFORM steps_tables REPLACE "\\.c$" "")
        list(SORT steps_tables)
        list(JOIN steps_tables ", " steps_tables)
        message(FATAL_ERROR "JANUS_TEST_RAM_STEPS is '${JANUS_TEST_RAM_STEPS}', which names no "
                            "table: there is no tests/support/steps/${JANUS_TEST_RAM_STEPS}.c. "
                            "The tables are: ${steps_tables}")
    endif()
    if(JANUS_TEST_RAM_HAPTICS)
        message(FATAL_ERROR "The haptics timing test and the watch test "
                            "'${JANUS_TEST_RAM_STEPS}' wrap the same calls (layer_input() and the "
                            "haptics backend's): set one of JANUS_TEST_RAM_HAPTICS and "
                            "JANUS_TEST_RAM_STEPS, not both")
    endif()
endif()
# The two tables of speeds say how a watch feels, and that one reads its pages from the flash, which
# the files of a RAM image are not in: they also go into an image to install, at which they run after
# each start, and in either language. For the bench only, and never a release
option(JANUS_TEST_STEPS_INSTALLED "The speed table goes into an image to install, not a RAM image" OFF)
set(JANUS_TEST_STEPS_LANGUAGE "" CACHE STRING
    "The language a speed table runs in, en or zh; empty for the one the watch is set to")
if((JANUS_TEST_STEPS_INSTALLED OR NOT JANUS_TEST_STEPS_LANGUAGE STREQUAL "")
   AND NOT JANUS_TEST_RAM_STEPS MATCHES "^(daily|ui)_speed$")
    message(FATAL_ERROR "JANUS_TEST_STEPS_INSTALLED and JANUS_TEST_STEPS_LANGUAGE are for the "
                        "tables daily_speed and ui_speed, not '${JANUS_TEST_RAM_STEPS}'")
endif()
if(JANUS_TEST_STEPS_INSTALLED AND JANUS_RAM_IMAGE)
    message(FATAL_ERROR "JANUS_TEST_STEPS_INSTALLED makes an image to install and JANUS_RAM_IMAGE "
                        "one that runs from RAM: set one of them")
endif()
if(NOT JANUS_TEST_STEPS_LANGUAGE MATCHES "^(en|zh)?$")
    message(FATAL_ERROR "JANUS_TEST_STEPS_LANGUAGE is '${JANUS_TEST_STEPS_LANGUAGE}', "
                        "not en or zh")
endif()
# Their screen stays dim, unless the command line says otherwise. An image to install has the
# memory of any other, which the file takes some of, and the brightness its watch is set to
if(JANUS_TEST_RAM_HAPTICS
   OR NOT (JANUS_TEST_RAM_STEPS STREQUAL "" OR JANUS_TEST_STEPS_INSTALLED))
    list(PREPEND EXTRA_CONF_FILE ${janus_root}/tests/support/watch_test.conf)
endif()

# This repository is the Zephyr module with the JanusOS layers; west only knows third_party/
list(APPEND EXTRA_ZEPHYR_MODULES ${janus_root})
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(janus C)

# Check only the production package. The negative test images deliberately
# carry invalid or missing pages to exercise firmware recovery.
set_property(GLOBAL PROPERTY JANUS_CHECK_PAGES TRUE)

target_sources(app PRIVATE main.c profile.c)
# The option and its symbol go together: one without the other would be an image that says it
# leaves the flash alone and does not, or one that does and cannot be told
if(CONFIG_JANUS_RAM_IMAGE AND NOT JANUS_RAM_IMAGE)
    message(FATAL_ERROR "CONFIG_JANUS_RAM_IMAGE does not make a RAM image: build it with "
                        "-DJANUS_RAM_IMAGE=ON, which sets it")
elseif(JANUS_RAM_IMAGE AND NOT CONFIG_JANUS_RAM_IMAGE)
    message(FATAL_ERROR "A RAM image without CONFIG_JANUS_RAM_IMAGE: an option given beside "
                        "main/ram_image.conf takes back what it sets, see the warning above")
endif()
if(JANUS_RAM_IMAGE)
    include(${CMAKE_CURRENT_LIST_DIR}/ram_image.cmake)
endif()
# What is recorded of a wearer is gone with the image, and nobody has one installed without knowing
if(CONFIG_JANUS_PULSE_RECORD AND NOT JANUS_RAM_IMAGE)
    message(FATAL_ERROR "CONFIG_JANUS_PULSE_RECORD (main/pulse_record.conf) is for an image that "
                        "runs from RAM: build it with -DJANUS_RAM_IMAGE=ON")
endif()
# The link has one place for the lines it gets (link/link_bt.c), and Zephyr's shell would have it
if(CONFIG_JANUS_PULSE_RECORD AND CONFIG_JANUS_SHELL)
    message(FATAL_ERROR "CONFIG_JANUS_PULSE_RECORD (main/pulse_record.conf) does not go with "
                        "CONFIG_JANUS_SHELL (shell/shell.conf): \"pulse\" could not be reached")
endif()
# One that gives the watch back to JBM by itself, and its faults (docs/development/ram-image.md,
# "Without a hand on the watch"). Kconfig would only warn, and build an image that keeps the watch
if(CONFIG_JANUS_RAM_IMAGE AND NOT CONFIG_JANUS_RAM_TEST AND
   (CONFIG_JANUS_RAM_TEST_LIFE_S OR NOT CONFIG_JANUS_RAM_FAULT_NONE))
    message(FATAL_ERROR "CONFIG_JANUS_RAM_TEST_LIFE_S and CONFIG_JANUS_RAM_TEST_FAULT_* are only "
                        "for an image with a lease: give it CONFIG_JANUS_RAM_TEST_LEASE_S as "
                        "well, in a build with Bluetooth")
endif()
if(CONFIG_JANUS_RAM_TEST)
    if(CONFIG_POWEROFF)
        message(FATAL_ERROR "CONFIG_JANUS_RAM_TEST_LEASE_S is for a watch nobody can turn on again: "
                            "give the image CONFIG_POWEROFF=n as well")
    endif()
    message(NOTICE "CONFIG_JANUS_RAM_TEST_LEASE_S: restarts after "
                   "${CONFIG_JANUS_RAM_TEST_LEASE_S} s without an allowed client")
    if(CONFIG_JANUS_RAM_TEST_LIFE_S)
        message(NOTICE "CONFIG_JANUS_RAM_TEST_LIFE_S: restarts ${CONFIG_JANUS_RAM_TEST_LIFE_S} s "
                       "after its start in any case")
    endif()
    target_sources(app PRIVATE ram_lease.c)
    target_link_libraries(app PRIVATE janus_link)
    if(NOT CONFIG_JANUS_RAM_FAULT_NONE)
        target_sources(app PRIVATE ram_fault.c)
    endif()
    if(CONFIG_JANUS_RAM_TEST_PROBE)
        target_sources(app PRIVATE ram_probe.c)
        target_sources_ifdef(CONFIG_SOC_SERIES_SF32LB52X app PRIVATE
                             ../ports/ram_probe_sf32lb52.c)
    endif()
    if(CONFIG_JANUS_RAM_TEST_FAULT_NO_RADIO)
        # An interface option, which every link of app carries: app itself is a library
        target_link_options(app INTERFACE LINKER:--wrap=bt_enable)
    endif()
endif()
target_sources_ifdef(CONFIG_JANUS_CPU_FREQ app PRIVATE ../ports/cpu_freq.c)
target_sources_ifdef(CONFIG_JANUS_TIMER_IDLE app PRIVATE ../ports/wake_buttons.c)
# The port's defaults, which ports/<board>/ overrides where it differs (ports/port.h)
target_sources(app PRIVATE ${janus_root}/ports/port_default.c)
# The simulator's parts that are JanusOS's alone: the port's calls, the fake services and the
# debug commands (ports/sim/sim_cmd.h)
if(janus_port STREQUAL "mps2")
    target_sources(app PRIVATE sim/${janus_port}.c sim/fake_data.c sim/fake_cover.c sim/sim_cmd.c
                   sim/clock.c sim/page.c)
    if(CONFIG_JANUS_RESOURCE_EDITOR)
        target_sources(app PRIVATE ${janus_root}/tests/support/resource_check.c)
    endif()
    target_include_directories(app PRIVATE sim)
    # strtok_r() in sim/sim_cmd.c
    target_compile_definitions(app PRIVATE _POSIX_C_SOURCE=200809L)
endif()
# Failing on purpose, for JBM's fallback on a watch (tests/Kconfig)
if(CONFIG_JANUS_TEST_FAULT_MS GREATER 0)
    target_sources(app PRIVATE ${janus_root}/tests/support/test_fault.c)
endif()
# The companion's service with an echo in place of the companion (tests/Kconfig)
if(CONFIG_JANUS_COMPANION_ECHO)
    target_sources(app PRIVATE ${janus_root}/tests/support/companion_echo.c)
    target_link_libraries(app PRIVATE janus_link)
endif()
# Larger on purpose, for the tests of the watch's layout (main/boards/hk10promax.cmake)
if(CONFIG_JANUS_TEST_CODE_PAD GREATER 0 OR CONFIG_JANUS_TEST_DATA_PAD GREATER 0)
    target_sources(app PRIVATE ${janus_root}/tests/support/test_pad.c)
endif()
target_include_directories(app PRIVATE ${janus_root}/ports)
# The warnings of the layers' own sources: the variable is the module's, not seen here
get_property(warnings GLOBAL PROPERTY JANUS_C_WARNINGS)
target_compile_options(app PRIVATE ${warnings})
# The whole version, CONFIG_JANUS_VERSION, the commit and CONFIG_JANUS_VARIANT, as
# janus_version.h, at every build (cmake/janus_version.cmake). A RAM image with the power diary is
# both, "ramtrace": with a sign between the two the longest version would not fit its readers'
# 28 characters (boot/version.h)
set(janus_variant "${CONFIG_JANUS_VARIANT}")
if(JANUS_RAM_IMAGE AND janus_variant STREQUAL "trace")
    set(janus_variant ramtrace)
endif()
set(version_dir ${ZEPHYR_BINARY_DIR}/include/generated/janus)
add_custom_target(janus_version
    COMMAND ${CMAKE_COMMAND} -DPROGRAM=janusos -DVERSION=${CONFIG_JANUS_VERSION}
            -DVARIANT=${janus_variant} -DMACRO=JANUS_VERSION_FULL -DROOT=${janus_root}
            -DOUT=${version_dir}/janus_version.h
            -P ${janus_root}/cmake/janus_version.cmake
    BYPRODUCTS ${version_dir}/janus_version.h)
add_dependencies(app janus_version)
target_include_directories(app PRIVATE ${version_dir})
# The services publish it in system/device, and their link to the web page tells it too
add_dependencies(janus_services janus_version)
target_include_directories(janus_services PRIVATE ${version_dir})
target_link_libraries(app PRIVATE janus_screen janus_wm janus_apps janus_gui janus_runtime janus_services
                      janus_datacenter janus_osal janus_power janus_boot janus_logram janus_drivers)

# Each app's memory, for rtm_app_memory()
get_property(apps GLOBAL PROPERTY janus_apps_memory)
janus_app_memory(app ${apps})

# The board's build: main/boards/<board>.cmake, for its sources and tests
set(janus_board_cmake ${CMAKE_CURRENT_LIST_DIR}/boards/${janus_port}.cmake)
if(EXISTS ${janus_board_cmake})
    include(${janus_board_cmake})
endif()

# The port's tests, if any: ctest --test-dir <build directory>
enable_testing()
if(TARGET janus_gui)
    add_test(NAME lvgl_boundaries
             COMMAND ${PYTHON_EXECUTABLE} -I
                     ${CMAKE_CURRENT_LIST_DIR}/../tests/scripts/lvgl_boundaries.py)
    # Every text style of every language pack drawn by fonts with its glyphs: the fonts rule of
    # tools/check/, which builds gui/fonts/ for the host (tools/check/fonts.py), on the
    # family.txt this build put on /sys and the coverage.txt it kept beside them
    add_test(NAME font_coverage
             COMMAND ${PYTHON_EXECUTABLE} -I ${CMAKE_CURRENT_LIST_DIR}/../tools/check/check.py
                     --rule fonts)
    set_tests_properties(font_coverage PROPERTIES ENVIRONMENT JANUS_FONT_BUILD=${CMAKE_BINARY_DIR})
endif()
if(TARGET janus_wm)
    set(wm_objects ${CMAKE_CURRENT_BINARY_DIR}/wm_objects.txt)
    file(GENERATE OUTPUT ${wm_objects} CONTENT "$<JOIN:$<TARGET_OBJECTS:janus_wm>,\n>")
    add_test(NAME wm_dependencies COMMAND ${CMAKE_COMMAND} -Dnm=${CMAKE_NM}
             -Dmanifest=${wm_objects}
             -P ${CMAKE_CURRENT_LIST_DIR}/../tests/scripts/wm_dependencies.cmake)
    # Only window management shows the system notice (wm/overlay/notice.h)
    add_test(NAME wm_notice_callers COMMAND ${CMAKE_COMMAND} -Dnm=${CMAKE_NM}
             -Dbuild=${CMAKE_BINARY_DIR}
             -P ${CMAKE_CURRENT_LIST_DIR}/../tests/scripts/wm_notice_callers.cmake)
endif()
if(EXISTS ${janus_port_dir}/CMakeLists.txt)
    add_subdirectory(${janus_port_dir} ports/${janus_port})
endif()
target_sources_ifdef(CONFIG_JANUS_EPIC_BENCHMARK app PRIVATE ../tests/support/epic_benchmark.c
                       ../tests/support/epic_matrix.c)
target_sources_ifdef(CONFIG_JANUS_EPIC_DRAW_TEST app PRIVATE ../tests/support/epic_draw_test.c)
target_sources_ifdef(CONFIG_JANUS_LAUNCHER_REPLAY app PRIVATE ../tests/support/launcher_replay.c)
target_sources_ifdef(CONFIG_JANUS_LIFECYCLE_TEST app PRIVATE ../tests/support/lifecycle.c)
target_sources_ifdef(CONFIG_JANUS_POWER_IDLE_HOOKS app PRIVATE power_idle.c)

# The haptics timing test shares the input, the screen and the motor with nothing, needs the real
# motor and the panel's own timeout, and belongs to the RAM image only
if(JANUS_TEST_RAM_HAPTICS)
    include(${janus_root}/tests/support/watch_test.cmake)
    janus_watch_test_checks("The haptics timing test")
    if(NOT CONFIG_JANUS_TIMER_IDLE)
        message(FATAL_ERROR "The haptics timing test waits for the panel to turn off by itself in "
                            "the board's low-power idle: JANUS_TIMER_IDLE is not in this "
                            "configuration")
    endif()
    # Zero keeps the panel on, and a shorter timeout blanks it before the run starts at 7 s
    if(NOT CONFIG_JANUS_SCREEN_IDLE_MS EQUAL 10000)
        message(FATAL_ERROR "The haptics timing test starts at 7 s with the panel on and waits for "
                            "it to turn off by itself: JANUS_SCREEN_IDLE_MS is "
                            "${CONFIG_JANUS_SCREEN_IDLE_MS}, not the normal 10000")
    endif()
    include(${janus_root}/tests/support/haptics_replay.cmake)
endif()

# A watch test that is a table of steps needs what every watch test does, and the devices the
# runner sends its events through: the crown, the touch panel whose points reach LVGL, and the
# port's crown delivery, which exists only with a screen timeout (ports/port_default.c). The name
# was checked before the configuration; any table goes, with no change here or in main.c
if(NOT JANUS_TEST_RAM_STEPS STREQUAL "")
    set(steps_test "The watch test '${JANUS_TEST_RAM_STEPS}'")
    include(${janus_root}/tests/support/watch_test.cmake)
    janus_watch_test_checks("${steps_test}")
    dt_nodelabel(crown_node NODELABEL crown)
    set(crown_okay FALSE)
    if(crown_node)
        dt_node_has_status(crown_okay PATH ${crown_node} STATUS okay)
    endif()
    if(NOT crown_okay)
        message(FATAL_ERROR "${steps_test} turns the crown through its input device: "
                            "there is no node labelled crown with status okay")
    endif()
    dt_chosen(touch_node PROPERTY "zephyr,touch")
    set(touch_okay FALSE)
    if(touch_node)
        dt_node_has_status(touch_okay PATH ${touch_node} STATUS okay)
    endif()
    if(NOT touch_okay OR NOT CONFIG_JANUS_SCREEN_TOUCH)
        message(FATAL_ERROR "${steps_test} taps and swipes through the touch panel: "
                            "there is no zephyr,touch device with status okay, or "
                            "JANUS_SCREEN_TOUCH is not in this configuration")
    endif()
    if(NOT CONFIG_JANUS_SCREEN_IDLE_MS GREATER 0)
        message(FATAL_ERROR "${steps_test} turns and presses the crown, which the port "
                            "sends to WM only with a screen timeout: JANUS_SCREEN_IDLE_MS is 0")
    endif()
    include(${janus_root}/tests/support/watch_steps.cmake)
endif()
