# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# The NAND flash device, janus,nand-bbm: flash_nand_bbm.c, and the file of hal_sifli it is built
# on, which hal_sifli's own build leaves out: sifli_bbm.c, the bad block manager, as
# third_party has it with our patch to it (zephyr/patches/hal_sifli/); with nand_table.c, the
# NAND chips SiFli's ROM knows (../nand/). And the flash map its partitions to the end of it
# take (flash_map_to_end.c).

if(NOT CONFIG_FLASH_NAND_BBM)
    return()
endif()

set(hal ${ZEPHYR_HAL_SIFLI_MODULE_DIR}/hal)
set(bbm ${hal}/src)

zephyr_library_named(janus_nand_bbm)
zephyr_library_sources(
    flash_nand_bbm.c
    ${bbm}/sifli_bbm.c
)
zephyr_library_sources_ifdef(CONFIG_FLASH_NAND_BBM_MAP_TO_END flash_map_to_end.c)
# The power diary's calls: empty without it, and then only their header is needed. A test of the
# flash alone has no osal, which the diary stands on
if(CONFIG_JANUS_USAGE)
    zephyr_library_link_libraries(janus_trace)
else()
    zephyr_library_include_directories(${ZEPHYR_CURRENT_MODULE_DIR}/trace/include)
endif()
set_source_files_properties(flash_nand_bbm.c flash_map_to_end.c PROPERTIES COMPILE_OPTIONS
    "${JANUS_C_WARNINGS}")
# Not our code, but for the patch: its warnings are SiFli's. sifli_bbm.c is given the
# HAL_ASSERT() it uses but does not include
set_source_files_properties(${bbm}/sifli_bbm.c PROPERTIES COMPILE_OPTIONS
    "-w;-include;${CMAKE_CURRENT_SOURCE_DIR}/bbm_assert.h")
target_include_directories(janus_nand_bbm PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../include)
# Off SiFli's chips, sifli_shim/ stands in for the SoC's register headers, which hal_sifli's
# headers include though neither file uses a register; ahead of every other include path
if(NOT CONFIG_SOC_FAMILY_SF32)
    target_include_directories(janus_nand_bbm BEFORE PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/sifli_shim)
endif()
target_include_directories(janus_nand_bbm PRIVATE ${hal}/include)
