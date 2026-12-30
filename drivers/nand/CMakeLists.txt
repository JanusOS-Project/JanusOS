# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Raw NAND drivers (../include/janus/drivers/nand.h).

# hal_sifli's table of the chips SiFli's boot ROM knows, which hal_sifli's own build leaves out,
# built as it is, from third_party; and what the MPI2 driver takes of each chip
if(CONFIG_JANUS_NAND_SF32LB_CHIPS)
    set(hal ${ZEPHYR_HAL_SIFLI_MODULE_DIR}/hal)
    zephyr_library_named(janus_nand_sf32lb_chips)
    zephyr_library_sources(nand_sf32lb_chip.c ${hal}/src/nand_table.c)
    zephyr_library_include_directories(../include)
    set_source_files_properties(nand_sf32lb_chip.c PROPERTIES COMPILE_OPTIONS
        "${JANUS_C_WARNINGS}")
    # Not our code, and not to be changed: its warnings are SiFli's
    set_source_files_properties(${hal}/src/nand_table.c PROPERTIES COMPILE_OPTIONS -w)
    # On SiFli's chips nand_table.c gets the HAL's headers, whose types it uses without
    # including; off them, ../flash/sifli_shim/ stands in for the SoC's register headers,
    # which hal_sifli's headers include though neither file uses a register, ahead of every
    # other include path
    if(CONFIG_SOC_FAMILY_SF32)
        set_source_files_properties(${hal}/src/nand_table.c PROPERTIES COMPILE_OPTIONS
            "-w;-include;bf0_hal.h")
    else()
        target_include_directories(janus_nand_sf32lb_chips BEFORE PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/../flash/sifli_shim)
    endif()
    target_include_directories(janus_nand_sf32lb_chips PRIVATE ${hal}/include)
endif()

if(CONFIG_JANUS_NAND_SF32LB_MPI)
    zephyr_library_named(janus_nand_sf32lb_mpi)
    zephyr_library_sources(nand_sf32lb_mpi.c)
    # Its early operations, before it starts (../include/janus/drivers/nand_early.h)
    zephyr_library_sources(nand_sf32lb_early.c)
    zephyr_library_include_directories(../include)
endif()

if(CONFIG_JANUS_NAND_SIM)
    zephyr_library_named(janus_nand_sim)
    zephyr_library_include_directories(../include)
    zephyr_library_sources(nand_sim.c)
    zephyr_library_sources(nand_sim_semihost.c)
endif()
