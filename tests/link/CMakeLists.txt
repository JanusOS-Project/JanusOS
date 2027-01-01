# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# The serial service's client as the link keeps it (link/client.c), the watch's one question
# (link/question.c) and the service's notifications (link/notify.c), with the log RAM and without
# Bluetooth: main.c and notify.c stand in for that, for the link's thread and for dfu, whose session
# has its own test (tests/dfu).

cmake_minimum_required(VERSION 3.20.0)
set(APPLICATION_CONFIG_DIR ${CMAKE_CURRENT_LIST_DIR}/../common)
list(APPEND EXTRA_ZEPHYR_MODULES ${CMAKE_CURRENT_LIST_DIR}/../..)
list(APPEND DTC_OVERLAY_FILE ${CMAKE_CURRENT_LIST_DIR}/../support/log_ram.overlay)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(link_test)

set(root ${CMAKE_CURRENT_SOURCE_DIR}/../..)
target_sources(app PRIVATE main.c notify.c ${root}/link/client.c ${root}/link/notify.c
               ${root}/link/question.c ../common/check.c ../common/exit.c)
target_include_directories(app PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/.. ${root}/link
                           ${root}/link/include ${root}/dfu/include)
target_link_libraries(app PRIVATE janus_logram)
get_property(warnings GLOBAL PROPERTY JANUS_C_WARNINGS)
target_compile_options(app PRIVATE ${warnings})
zephyr_link_libraries(-Wl,--wrap=z_impl_sys_csrand_get)
# The link's own options depend on Bluetooth
if(TEST_PEER)
    # A made up one, of the addresses set aside for documentation (RFC 9542)
    set(peer "00:00:5e:00:53:AF")
    set(addr ${ZEPHYR_BASE}/subsys/bluetooth/host/addr.c)
    target_sources(app PRIVATE ${root}/link/client_test_peer.c ${addr})
    # Zephyr's own file, which our warnings are not for
    set_source_files_properties(${addr} PROPERTIES COMPILE_OPTIONS -w)
endif()
target_compile_definitions(app PRIVATE CONFIG_JANUS_LINK_LOG_LEVEL=3 CONFIG_BT_ATT_TX_COUNT=4
                           CONFIG_JANUS_LINK_TEST_PEER="${peer}")
if(TEST_JBM)
    target_compile_definitions(app PRIVATE CONFIG_JANUS_LINK_SECOND_ADDRESS=1)
endif()
if(TEST_RAM_IMAGE)
    target_compile_definitions(app PRIVATE CONFIG_JANUS_LINK_NEW_ADDRESS=1)
endif()
