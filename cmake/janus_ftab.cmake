# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# The SF32LB52's ftab, the boot ROM's partition table at the NAND's 0x0.

# janus_ftab_generate(<target>)
#
# With the partitions in the devicetree (ftab_partition, ftab_backup_partition,
# vendor_boot_partition, and jbm_a_partition and jbm_b_partition, the table's code
# slots), makes with tools/gen_ftab.py ${CMAKE_BINARY_DIR}/ftab.bin, the table of Janus, which
# boots JBM and whose slots go into the watch's backup table, and ftab_backup.bin, the same with
# the backup's state, from their offsets and sizes and the flash's erase block and page, so that
# the layout is only written in the devicetree. <target> gets ftab.bin.inc, for boot/ftab.c to
# include. Beside them the tables a simulator's flash can start with, each with its backup:
# ftab_sim.bin, taken over, JBM in slot A, and ftab_vendor.bin, the original one, and the
# tables of each model, ftab_vendor_<model>.bin (tools/gen_ftab.py).
function(janus_ftab_generate target)
    get_filename_component(root ${CMAKE_CURRENT_FUNCTION_LIST_DIR}/.. ABSOLUTE)
    set(args "")
    foreach(pair ftab:ftab_partition boot:vendor_boot_partition code-a:jbm_a_partition
                 code-b:jbm_b_partition)
        string(REPLACE ":" ";" pair ${pair})
        list(GET pair 0 opt)
        list(GET pair 1 label)
        dt_nodelabel(path NODELABEL ${label})
        if(NOT path)
            message(FATAL_ERROR "janus_ftab_generate: no ${label} in the devicetree")
        endif()
        dt_reg_addr(off PATH ${path})
        dt_reg_size(size PATH ${path})
        list(APPEND args --${opt} ${off},${size})
    endforeach()
    # The partitions' flash, the soc-nv-flash node they are in
    string(REGEX REPLACE "/partitions/[^/]+$" "" flash_node ${path})
    dt_prop(block PATH ${flash_node} PROPERTY erase-block-size)
    dt_prop(page PATH ${flash_node} PROPERTY write-block-size)

    set(out ${CMAKE_BINARY_DIR}/ftab.bin)
    set(backup ${CMAKE_BINARY_DIR}/ftab_backup.bin)
    set(sims "")
    foreach(name ftab_sim ftab_vendor ftab_vendor_promax
                 ftab_vendor_promax_installed ftab_vendor_promaxplus ftab_vendor_ultra3
                 ftab_vendor_unknown ftab_vendor_strange ftab_vendor_old_a ftab_vendor_old_b)
        list(APPEND sims ${CMAKE_BINARY_DIR}/${name}.bin ${CMAKE_BINARY_DIR}/${name}_backup.bin)
    endforeach()
    add_custom_command(OUTPUT ${out} ${backup} ${sims}
        COMMAND ${PYTHON_EXECUTABLE} ${root}/tools/gen_ftab.py ${args} --block ${block}
                --page ${page} --main ${out} --backup ${backup} --sim-dir ${CMAKE_BINARY_DIR}
        DEPENDS ${root}/tools/gen_ftab.py
        COMMENT "Making the ftab")
    generate_inc_file_for_target(${target} ${out} ${CMAKE_CURRENT_BINARY_DIR}/ftab.bin.inc)
    target_include_directories(${target} PRIVATE ${CMAKE_CURRENT_BINARY_DIR})
endfunction()
