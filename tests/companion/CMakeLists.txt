# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# The companion's tests: a phone in memory against the host, the protocols, the features and the
# services under them, all as in the firmware.

cmake_minimum_required(VERSION 3.20.0)
# prj.conf and the board files are shared by every test, in ../common
set(APPLICATION_CONFIG_DIR ${CMAKE_CURRENT_LIST_DIR}/../common)
set(EXTRA_CONF_FILE ${CMAKE_CURRENT_LIST_DIR}/companion.conf)
# The flash and its partitions, as the firmware has them
include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/janus_app_board.cmake)
janus_app_board_overlay(${CMAKE_CURRENT_LIST_DIR}/../../main EXTRA_DTC_OVERLAY_FILE)
# This repository is the Zephyr module with the JanusOS layers; west only knows third_party/
list(APPEND EXTRA_ZEPHYR_MODULES ${CMAKE_CURRENT_LIST_DIR}/../..)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(companion_test)

set(root ${CMAKE_CURRENT_SOURCE_DIR}/../..)
target_sources(app PRIVATE
    main.c
    link.c
    phone.c
    test_vectors.c
    test_session.c
    test_features.c
    test_phone_features.c
    test_events.c
    test_heart.c
    test_media.c
    lines.c
    test_lines.c
    test_hostile.c
    ../common/check.c
    ../common/exit.c
    # The fake step sensor and the battery, as in the simulator's firmware
    ../../drivers/sensor/sim_health.c
    ../../ports/sim/sim_battery.c
)

# The conformance vectors as C
file(GLOB schemas CONFIGURE_DEPENDS ${root}/companion/proto/janus/companion/v1/*.proto)
set(vectors_c ${CMAKE_CURRENT_BINARY_DIR}/vectors.c)
add_custom_command(OUTPUT ${vectors_c}
    COMMAND ${PYTHON_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/gen_vectors.py ${vectors_c}
    DEPENDS gen_vectors.py ${root}/tools/companion/vectors.py ${root}/tools/companion/jcp.py
            ${root}/companion/vectors/packets.json ${root}/companion/vectors/messages.json
            ${root}/companion/vectors/features.json
            ${schemas}
    COMMENT "Making the companion's conformance vectors"
    VERBATIM)
target_sources(app PRIVATE ${vectors_c})

get_property(warnings GLOBAL PROPERTY JANUS_C_WARNINGS)
target_compile_options(app PRIVATE ${warnings})
target_link_libraries(app PRIVATE janus_companion janus_companion_janus janus_companion_proto
                      janus_services janus_datacenter janus_osal janus_drivers janus_resources)
# The heart rate's history, which a board without the sensor does not have (test_heart.c)
zephyr_link_libraries(-Wl,--wrap=dc_query)
# The version system/device publishes
include(${CMAKE_CURRENT_LIST_DIR}/../common/version.cmake)
# The packets, private to the protocol, which the phone here speaks with too; the endpoint's
# contract; and the battery
target_include_directories(app PRIVATE ${CMAKE_CURRENT_SOURCE_DIR} ${root}/companion
                           ${root}/link/include ${root}/ports/sim)
