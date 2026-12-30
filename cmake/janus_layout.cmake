# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# The tests of the watch's layout of the PSRAM (boards/hk/hk10promax/psram.ld), for the
# JBM's build and JanusOS's: janus_layout_tests(JBM|janus CODE_PAD DATA_PAD) adds
#   <what>_layout     this build laid out as it is to be (tests/scripts/psram_layout.py)
#   <what>_too_big    the same program with CODE_PAD bytes more of code, built again: fails
#   <what>_data_big   and with DATA_PAD bytes more of data: fails
# The two builds are of tests/Kconfig's pads, in one more build directory, one after the other.

function(janus_layout_tests what code_pad data_pad)
    dt_nodelabel(psram NODELABEL psram)
    dt_reg_addr(sbus PATH ${psram})
    dt_reg_size(size PATH ${psram})
    dt_nodelabel(psram_code NODELABEL psram_code)
    dt_reg_addr(cbus PATH ${psram_code})
    dt_nodelabel(jbm NODELABEL jbm_a_partition)
    dt_reg_size(jbm_slot PATH ${jbm})
    dt_nodelabel(code NODELABEL code_a_partition)
    dt_reg_size(code_slot PATH ${code})
    set(prebuilt)
    if(what STREQUAL "janus")
        list(APPEND prebuilt --prebuilt $<TARGET_FILE:zephyr_pre1>)
    endif()
    add_test(NAME ${what}_layout
             COMMAND ${PYTHON_EXECUTABLE} -I ${janus_root}/tests/scripts/psram_layout.py
                     --nm ${CMAKE_NM} --elf ${ZEPHYR_BINARY_DIR}/zephyr.elf
                     ${prebuilt} --bin ${ZEPHYR_BINARY_DIR}/zephyr.bin --psram ${sbus},${cbus},${size}
                     --slots ${jbm_slot},${code_slot} ${what})
    set_tests_properties(${what}_layout PROPERTIES PASS_REGULAR_EXPRESSION "layout: ${what} passed")

    set(dir ${CMAKE_BINARY_DIR}/too_big)
    set(build ${CMAKE_COMMAND} -E env ZEPHYR_TOOLCHAIN_VARIANT=${ZEPHYR_TOOLCHAIN_VARIANT}
        west build -b ${BOARD}/${BOARD_QUALIFIERS} -d ${dir} ${APPLICATION_SOURCE_DIR} --)
    add_test(NAME ${what}_too_big
             COMMAND ${build} -DCONFIG_JANUS_TEST_CODE_PAD=${code_pad}
                     -DCONFIG_JANUS_TEST_DATA_PAD=0)
    add_test(NAME ${what}_data_big
             COMMAND ${build} -DCONFIG_JANUS_TEST_CODE_PAD=0
                     -DCONFIG_JANUS_TEST_DATA_PAD=${data_pad})
    set_tests_properties(${what}_too_big PROPERTIES
        PASS_REGULAR_EXPRESSION "region `FLASH' overflowed|cannot move location counter backwards"
        RESOURCE_LOCK ${dir} TIMEOUT 1200)
    set_tests_properties(${what}_data_big PROPERTIES
        PASS_REGULAR_EXPRESSION "region `RAM' overflowed"
        DEPENDS ${what}_too_big RESOURCE_LOCK ${dir} TIMEOUT 1200)
endfunction()
