# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# The tests of a build with a radio (main/boards/mps2_radio.conf), in QEMU with a phone beside it
# (docs/development/testing.md, "A phone for QEMU"), added to the build's ctest in place of
# mps2_tests.cmake's: those go by the board's clock, which a Bluetooth controller cannot.

find_package(Python3 REQUIRED COMPONENTS Interpreter)
if(DEFINED ENV{JANUS_BUMBLE_PYTHON})
    set(bumble_python $ENV{JANUS_BUMBLE_PYTHON})
else()
    set(bumble_python ${Python3_EXECUTABLE})
endif()
set(JANUS_BUMBLE_PYTHON ${bumble_python} CACHE FILEPATH
    "A Python that has Bumble (pip install bumble), for the tests with a phone; skipped without")

if(CONFIG_JANUS_RAM_IMAGE)
    # Its addresses alone, which are what sets its link apart. A JBM starts it, one with a radio, and
    # both keep what a watch does over a reset (docs/development/testing.md, "The RAM image")
    set(JANUS_RAM_IMAGE_JBM_BUILD "" CACHE PATH
        "Build directory of a JBM that starts programs from RAM, for the tests of the RAM image")
    if(NOT JANUS_RAM_IMAGE_JBM_BUILD)
        message(STATUS "RAM image: no JANUS_RAM_IMAGE_JBM_BUILD: no test of its link")
        return()
    endif()
    dt_nodelabel(ram_record NODELABEL boot_record_partition)
    dt_reg_addr(ram_record_at PATH ${ram_record})
    add_test(NAME qemu_link_ram_image
             COMMAND ${JANUS_BUMBLE_PYTHON} ${janus_root}/tests/scripts/ram_image_link.py
                     --bridge ${bridge} --jbm ${JANUS_RAM_IMAGE_JBM_BUILD}/zephyr/zephyr.elf
                     --image ${fw} --dir ${CMAKE_BINARY_DIR} --record ${ram_record_at})
    set_tests_properties(qemu_link_ram_image PROPERTIES
        LABELS companion TIMEOUT 240 SKIP_RETURN_CODE 77)
    # One that gives the watch back to JBM by itself, or fails on purpose (main/Kconfig): the cases
    # of the fault it is built with
    if(CONFIG_JANUS_RAM_TEST)
        # It is the lease that ends this image, and none of it lasts that long
        set_tests_properties(qemu_link_ram_image PROPERTIES DISABLED TRUE)
        if(CONFIG_JANUS_RAM_FAULT_NONE AND CONFIG_JANUS_RAM_TEST_LIFE_S)
            set(lease_cases life)
        elseif(CONFIG_JANUS_RAM_FAULT_NONE)
            set(lease_cases alone allowed stranger power_off)
        elseif(CONFIG_JANUS_RAM_TEST_FAULT_CRASH)
            set(lease_cases crash)
        elseif(CONFIG_JANUS_RAM_TEST_FAULT_HANG)
            set(lease_cases hang)
        elseif(CONFIG_JANUS_RAM_TEST_FAULT_HANG_LOCKED)
            set(lease_cases hang_locked)
        else()
            set(lease_cases no_radio)
        endif()
        foreach(case ${lease_cases})
            add_test(NAME qemu_ram_lease_${case}
                     COMMAND ${JANUS_BUMBLE_PYTHON} ${janus_root}/tests/scripts/ram_lease.py
                             --bridge ${bridge}
                             --jbm ${JANUS_RAM_IMAGE_JBM_BUILD}/zephyr/zephyr.elf --image ${fw}
                             --dir ${CMAKE_BINARY_DIR} --record ${ram_record_at}
                             --lease ${CONFIG_JANUS_RAM_TEST_LEASE_S}
                             --life ${CONFIG_JANUS_RAM_TEST_LIFE_S}
                             --fault-at ${CONFIG_JANUS_RAM_TEST_FAULT_S} ${case})
            set_tests_properties(qemu_ram_lease_${case} PROPERTIES
                LABELS companion TIMEOUT 240 SKIP_RETURN_CODE 77)
        endforeach()
    endif()
    return()
endif()
if(CONFIG_JANUS_COMPANION_ECHO)
    # Each in a run of its own; those that wait for 20 or 30 s limits take that long. The timeout
    # is for one that hangs: a busy computer makes them slower and has to change nothing else
    set(link_scenarios advertise refusals pair pair_private no_on_watch no_on_phone nobody_answers
        phone_never_answers lost key_lost forget forget_one many mtu window overrun goodbye unheard
        restart web_page page_asked one_question session script)
elseif(CONFIG_JANUS_COMPANION AND NOT CONFIG_JANUS_COMPANION_HOST)
    # The service, and nobody who has taken it
    set(link_scenarios no_owner)
elseif(CONFIG_JANUS_COMPANION)
    # JanusOS as it is. The phone reads the messages with the schemas as protoc describes them, and
    # not with code made from them, which would have to fit that Python's version of protobuf
    set(link_scenarios whole whole_console whole_music whole_automatic whole_language
        whole_features whole_forget whole_update)
    set(proto_dir ${janus_root}/companion/proto)
    set(proto_desc ${CMAKE_BINARY_DIR}/companion.desc)
    file(GLOB protos CONFIGURE_DEPENDS ${proto_dir}/janus/companion/v1/*.proto)
    add_custom_command(OUTPUT ${proto_desc}
                       COMMAND ${PYTHON_EXECUTABLE} -m grpc_tools.protoc -I ${proto_dir}
                               --include_imports --descriptor_set_out=${proto_desc} ${protos}
                       DEPENDS ${protos}
                       VERBATIM)
    add_custom_target(companion_desc ALL DEPENDS ${proto_desc})
    set(link_schemas --schemas ${proto_desc})
else()
    # The web page's link as it is without the companion
    set(link_scenarios page_alone page_asked page_peer page_panel page_untrusted page_phy page_flood
        page_deaf page_gone)
    # Which JBM is beside it: one of the boot chain's tests, which takes the watch over and updates
    # itself on the same flash (docs/development/testing.md, "A phone for QEMU")
    set(JANUS_CHAIN_JBM_BUILD "" CACHE PATH
        "Build directory of a JBM of the boot chain's tests, for the page that is told its version")
    if(JANUS_CHAIN_JBM_BUILD)
        dt_nodelabel(link_record NODELABEL boot_record_partition)
        dt_reg_addr(link_record_at PATH ${link_record})
        add_test(NAME qemu_link_page_jbm
                 COMMAND ${JANUS_BUMBLE_PYTHON} ${janus_root}/tests/scripts/jbm_version_link.py
                         --bridge ${bridge} --jbm ${JANUS_CHAIN_JBM_BUILD} --firmware ${fw}
                         --dir ${CMAKE_BINARY_DIR} --record ${link_record_at})
        set_tests_properties(qemu_link_page_jbm PROPERTIES
            LABELS companion TIMEOUT 240 SKIP_RETURN_CODE 77)
    else()
        message(STATUS "web page: no JANUS_CHAIN_JBM_BUILD: no test of the version of JBM")
    endif()
    # And a JBM with a radio of its own, which lets one client in by itself
    set(JANUS_PEER_JBM_BUILD "" CACHE PATH
        "Build directory of a JBM with a radio and tests/support/link_peer.conf, for the client it lets in")
    if(JANUS_PEER_JBM_BUILD)
        dt_nodelabel(link_record NODELABEL boot_record_partition)
        dt_reg_addr(link_record_at PATH ${link_record})
        add_test(NAME qemu_link_peer_jbm
                 COMMAND ${JANUS_BUMBLE_PYTHON} ${janus_root}/tests/scripts/jbm_peer_link.py
                         --bridge ${bridge} --jbm ${JANUS_PEER_JBM_BUILD}
                         --dir ${CMAKE_BINARY_DIR} --record ${link_record_at})
        set_tests_properties(qemu_link_peer_jbm PROPERTIES
            LABELS companion TIMEOUT 240 SKIP_RETURN_CODE 77)
    else()
        message(STATUS "web page: no JANUS_PEER_JBM_BUILD: no test of the client a JBM lets in")
    endif()
endif()
foreach(scenario IN LISTS link_scenarios)
    add_test(NAME qemu_link_${scenario}
             COMMAND ${JANUS_BUMBLE_PYTHON} ${janus_root}/tests/scripts/companion_link.py
                     ${scenario} --bridge ${bridge} --firmware ${fw} --dir ${CMAKE_BINARY_DIR}
                     ${link_schemas})
    set_tests_properties(qemu_link_${scenario} PROPERTIES
        LABELS companion TIMEOUT 240 SKIP_RETURN_CODE 77)
endforeach()
