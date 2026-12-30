# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# The HK10 Pro Max board: its linker script, the code-offset measurement, and the layout tests.
# The default display port delegates CPU idle and wake routing to ports/hk10promax.

# Fix the image address before Zephyr scans kernel objects in the prebuilt ELF.
if(NOT TARGET zephyr_pre1 OR NOT TARGET linker_zephyr_prebuilt_script_target)
    message(FATAL_ERROR "HK10 needs an unaligned link before the prebuilt link")
endif()
set(measured zephyr_pre0)
dt_nodelabel(psram_path NODELABEL psram)
dt_reg_size(psram_size PATH ${psram_path})
dt_nodelabel(slot_path NODELABEL code_a_partition)
dt_reg_size(slot_size PATH ${slot_path})
set(offset_h ${ZEPHYR_BINARY_DIR}/include/generated/zephyr/janus_code_offset.h)
add_custom_command(
    OUTPUT ${offset_h}
    COMMAND ${CMAKE_COMMAND} -DNM=${CMAKE_NM} -DELF=$<TARGET_FILE:${measured}>
            -DPSRAM=${psram_size} -DSLOT=${slot_size} -DOUT=${offset_h}
            -P ${CMAKE_CURRENT_LIST_DIR}/code_offset.cmake
    DEPENDS ${measured} ${CMAKE_CURRENT_LIST_DIR}/code_offset.cmake)
add_custom_target(janus_code_offset DEPENDS ${offset_h})
add_dependencies(linker_zephyr_prebuilt_script_target janus_code_offset)
add_dependencies(linker_zephyr_final_script_target janus_code_offset)

# JanusOS laid out as it is to be, and failing to build when it is too large: 3.25 MB more of
# code is more than a code slot's 3.75 MB, 4.5 MB more of data more than the 4.25 MB below the
# most code there may be
include(${janus_root}/cmake/janus_layout.cmake)
janus_layout_tests(janus 3407872 4718592)
target_sources(app PRIVATE boards/hk10promax_mpu.c)

if(CONFIG_SF32LB52X_DEEP_SLEEP)
    set(probe_checks)
    if(CONFIG_JANUS_POWER_STATS AND CONFIG_JANUS_TIMER_IDLE)
        list(APPEND probe_checks --data-probe)
    endif()
    if(CONFIG_SF32LB52X_PM_VERIFY_IMAGE)
        list(APPEND probe_checks --image-probe)
    endif()
    if(CONFIG_SF32LB52X_DVFS)
        list(APPEND probe_checks --dvfs)
    endif()
    add_test(NAME janus_sleep_layout
             COMMAND ${PYTHON_EXECUTABLE} -I ${janus_root}/tests/scripts/sleep_layout.py
                     --objdump ${CMAKE_OBJDUMP} --elf ${ZEPHYR_BINARY_DIR}/zephyr.elf
                     --bin ${ZEPHYR_BINARY_DIR}/zephyr.bin ${probe_checks})
elseif(CONFIG_JANUS_TIMER_IDLE AND CONFIG_JANUS_SCREEN_POWER_DOWN AND CONFIG_JANUS_CPU_FREQ
       AND CONFIG_JANUS_POWER_STATS AND NOT CONFIG_LTO)
    add_test(NAME janus_idle_clocks
             COMMAND ${PYTHON_EXECUTABLE} -I ${janus_root}/tests/scripts/sleep_layout.py
                     --objdump ${CMAKE_OBJDUMP} --elf ${ZEPHYR_BINARY_DIR}/zephyr.elf
                     --bin ${ZEPHYR_BINARY_DIR}/zephyr.bin --timer-only)
endif()

if(CONFIG_BLIT_SF32LB_EPIC)
    add_test(NAME janus_epic_dependencies
             COMMAND ${CMAKE_COMMAND} -Dnm=${CMAKE_NM}
                     -Ddriver=$<TARGET_FILE:janus_epic>
                     -Dimage=${ZEPHYR_BINARY_DIR}/zephyr.elf
                     -P ${janus_root}/tests/scripts/epic_dependencies.cmake)
endif()
