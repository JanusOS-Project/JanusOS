# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# janus_link: the link to the web page (link/link.h), JBM's and JanusOS's: the log RAM and the
# crash record offered over it, and Bluetooth where the program has it (link_bt.c, and client.c for
# who may use it), with CONFIG_JANUS_COMPANION a companion's service and pairing too (companion.c,
# pairing.c); the simulator's JBM has its own link in its place (jbm/sim/link_sim.c).

janus_add_layer(link EXCLUDE "^(link_bt|notify|peer|phy|client|client_test|question|companion|pairing)\\.c$"
                DEPS janus_dfu janus_logram janus_shell PRIVATE_DEPS zephyr_interface kernel)
if(CONFIG_BT)
    # Without hal_sifli's blobs, its code for the LCPU, the Bluetooth controller, is built
    # empty, with a warning only: the LCPU is then started with nothing to run and Bluetooth
    # never comes up. Stop the build instead
    if(CONFIG_BT_SF32LB AND
       NOT EXISTS ${ZEPHYR_HAL_SIFLI_MODULE_DIR}/zephyr/blobs/sf32lb52_lcpu.h)
        message(FATAL_ERROR "hal_sifli's blobs are missing, the LCPU would run nothing: "
                            "west blobs fetch hal_sifli (tools/setup.sh does)")
    endif()
    target_sources(janus_link PRIVATE link_bt.c notify.c peer.c phy.c client.c question.c)
    target_link_libraries(janus_link PRIVATE janus_osal janus_power)
    target_sources_ifdef(CONFIG_JANUS_COMPANION janus_link PRIVATE companion.c pairing.c)
    if(CONFIG_JANUS_LINK_TEST_ANSWER)
        target_sources(janus_link PRIVATE client_test.c)
        message(NOTICE "CONFIG_JANUS_LINK_TEST_ANSWER: the console lets a client in")
    endif()
endif()
if(CONFIG_JANUS_TRACE_REPORT)
    target_link_libraries(janus_link PRIVATE janus_trace)
endif()
