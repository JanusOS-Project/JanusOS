# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Janus Boot Manager, a program of its own beside JanusOS (main/), for the same boards:
#
#   west build -b mps2/an521/cpu0/janus -d build/jbm-qemu jbm
#
# The board as it is, with JBM's options there and the parts it brings up itself in
# boards/<board>.conf and .overlay, which Zephyr finds by itself, a variant without files of its
# own going on its board's (cmake/janus_app_board.cmake); JBM's own calls on it in
# boards/<board>.c (ports/port.h), its build and tests in boards/<board>.cmake, the simulator's
# screens from JanusOS's ports/<board>/.

cmake_minimum_required(VERSION 3.20.0)

set(janus_root ${CMAKE_CURRENT_LIST_DIR}/..)
include(${janus_root}/cmake/janus_app_board.cmake)
# The board's own files, when its variant has none and Zephyr finds none of its names
janus_app_board_extra(${CMAKE_CURRENT_LIST_DIR} conf janus_board_conf)
janus_app_board_extra(${CMAKE_CURRENT_LIST_DIR} overlay janus_board_overlay)
if(janus_board_conf)
    list(APPEND EXTRA_CONF_FILE ${janus_board_conf})
endif()
if(janus_board_overlay)
    list(APPEND EXTRA_DTC_OVERLAY_FILE ${janus_board_overlay})
endif()
string(REGEX REPLACE "[/@].*" "" janus_port "${BOARD}")
set(janus_port_dir ${janus_root}/ports/${janus_port})
janus_app_board_file(${CMAKE_CURRENT_LIST_DIR} cmake jbm_board_cmake)
if(NOT jbm_board_cmake)
    message(FATAL_ERROR "Janus Boot Manager does not support board '${BOARD}' yet: "
                        "there is no jbm/boards/<board>.cmake")
endif()

list(APPEND EXTRA_ZEPHYR_MODULES ${janus_root})
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(janus_jbm C)

# JBM is built of osal and the layers it shares with JanusOS, none of JanusOS's own: one turned
# on, by a board's or a test's configuration, would bring what it needs of Zephyr along
foreach(layer JANUS_SERVICES JANUS_RUNTIME JANUS_GUI)
    if(CONFIG_${layer})
        message(FATAL_ERROR "JBM is built with CONFIG_${layer}, a layer of JanusOS's")
    endif()
endforeach()

# JBM's layers, bottom up: a library each, which sees only the layers below it (janus_add_layer)
foreach(layer guard watch jobs session front start)
    add_subdirectory(${layer})
endforeach()
# And what the include paths cannot hold them to: no HAL, the flash written by jobs/ and guard/
# only, no job including another's header (cmake/jbm_layer_check.cmake)
include(${janus_root}/cmake/jbm_layer_check.cmake)
jbm_layer_check(${CMAKE_CURRENT_LIST_DIR})
target_link_libraries(app PRIVATE janus_jbm_start janus_jbm_front janus_jbm_session janus_jbm_jobs
                      janus_jbm_watch janus_jbm_guard)

target_sources(app PRIVATE main.c)
# The port's defaults, as JanusOS's, which jbm/boards/<board>.c overrides (ports/port.h)
target_sources(app PRIVATE ${janus_root}/ports/port_default.c)
target_include_directories(app PRIVATE ${janus_root}/ports)
# The warnings of the layers' own sources: the variable is the module's, not seen here
get_property(warnings GLOBAL PROPERTY JANUS_C_WARNINGS)
target_compile_options(app PRIVATE ${warnings})
target_link_libraries(app PRIVATE janus_screen janus_link janus_dfu janus_shell janus_logram janus_boot
                      janus_drivers janus_osal janus_lvgl)
# The whole version, CONFIG_JBM_VERSION, the commit and CONFIG_JBM_VARIANT, as jbm_version.h,
# at every build (cmake/janus_version.cmake)
set(version_dir ${ZEPHYR_BINARY_DIR}/include/generated/jbm)
add_custom_target(janus_jbm_version
    COMMAND ${CMAKE_COMMAND} -DPROGRAM=jbm -DVERSION=${CONFIG_JBM_VERSION}
            -DVARIANT=${CONFIG_JBM_VARIANT} -DMACRO=JBM_VERSION_FULL -DROOT=${janus_root}
            -DOUT=${version_dir}/jbm_version.h
            -P ${janus_root}/cmake/janus_version.cmake
    BYPRODUCTS ${version_dir}/jbm_version.h)
add_dependencies(app janus_jbm_version)
target_include_directories(app PRIVATE ${version_dir})
# The takeover records the version that took the watch over (jobs/takeover/), and the start tells
# the web page (start/wake.c)
foreach(layer jobs start)
    add_dependencies(janus_jbm_${layer} janus_jbm_version)
    target_include_directories(janus_jbm_${layer} PRIVATE ${version_dir})
endforeach()
# Larger on purpose, for the tests of the watch's layout (boards/hk10promax.cmake)
if(CONFIG_JANUS_TEST_CODE_PAD GREATER 0 OR CONFIG_JANUS_TEST_DATA_PAD GREATER 0)
    target_sources(app PRIVATE ${janus_root}/tests/support/test_pad.c)
endif()
# Failing on purpose, for the test of its own update's trial on a watch
if(CONFIG_JANUS_TEST_FAULT_MS GREATER 0)
    target_sources(app PRIVATE ${janus_root}/tests/support/test_fault.c)
endif()

# QEMU battery, link and commands
if(janus_port STREQUAL "mps2")
    target_sources(app PRIVATE
        sim/board_sim.c
        sim/page.c
        sim/sim_cmd.c
        sim/touch_sim.c
        ${janus_root}/ports/sim/sim_battery.c
        ${janus_root}/ports/sim/sim_log.c)
    # With a radio (boards/mps2_radio.conf) the link is the watch's own (link/link_bt.c), and the
    # address made from the ID JanusOS has there too
    if(CONFIG_BT)
        target_sources(app PRIVATE ${janus_port_dir}/device_id.c)
    else()
        target_sources(app PRIVATE sim/link_sim.c)
    endif()
    target_include_directories(app PRIVATE sim ${janus_root}/ports/sim)
    # A JBM that ends as soon as its start is counted needs what the watch has by then
    if(CONFIG_JBM_TEST_EARLY_FAULT OR CONFIG_JBM_TEST_EARLY_SPIN)
        target_sources(app PRIVATE sim/early.c)
    endif()

    # The recordings of the web page sending a package, which the "send_janus" command
    # replays, as arrays rec_<name> in recordings.h
    set(gen ${ZEPHYR_BINARY_DIR}/include/generated/jbm)
    set(header "/* Generated by jbm/CMakeLists.txt from tests/dfu/rec/. Do not edit. */\n")
    foreach(name good code-only jbm ram restart abort refused pick-promax-good
                 pick-promaxplus-refused sys-sparse lost jbm-lost stall stop-abort)
        set(rec ${janus_root}/tests/dfu/rec/${name}.rec)
        string(MAKE_C_IDENTIFIER ${name} id)
        generate_inc_file_for_target(app ${rec} ${gen}/${name}.rec.inc)
        string(APPEND header
               "static const uint8_t rec_${id}[] = {\n#include \"${name}.rec.inc\"\n};\n")
    endforeach()
    file(WRITE ${gen}/recordings.h.tmp "${header}")
    file(COPY_FILE ${gen}/recordings.h.tmp ${gen}/recordings.h ONLY_IF_DIFFERENT)
    target_include_directories(app PRIVATE ${gen})
endif()

enable_testing()
include(${jbm_board_cmake})

# The layer rules' check of a tree that breaks each, which it is to refuse, and of one that names
# what they forbid in comments only, which it is to take (tests/scripts/jbm_layer_check_case.cmake)
set(jbm_layer_expect
    hal "front/screen.c: reaches the chip past the drivers"
    write "session/menu.c: writes the flash \\(region_write\\) outside jobs/ and guard/"
    early "start/early_back.c: writes the flash \\(nand_early_write\\) outside jobs/ and guard/"
    unlock "session/menu.c: writes the flash \\(nand_unlock\\) outside jobs/ and guard/"
    jobs "jobs/install/install.c: job install includes job self's header"
    comments "JBM's layer rules hold of")
while(jbm_layer_expect)
    list(POP_FRONT jbm_layer_expect case expect)
    add_test(NAME jbm_layer_check_${case}
             COMMAND ${CMAKE_COMMAND} -DCASE=${case} -DDIR=${CMAKE_BINARY_DIR}/jbm_layer_check_${case}
                     -P ${janus_root}/tests/scripts/jbm_layer_check_case.cmake)
    set_tests_properties(jbm_layer_check_${case} PROPERTIES PASS_REGULAR_EXPRESSION "${expect}")
endwhile()
