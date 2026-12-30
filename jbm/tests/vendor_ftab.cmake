# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# The original two tables in a simulator's flash file, as on a watch before JanusOS, through the
# fake NAND's host tool:
#
#   cmake -DMODE=put|check -DPYTHON=EXE -DSIMNAND=tools/simnand.py -DFLASH=FILE
#         -DMAIN=ftab_vendor.bin -DBACKUP=ftab_vendor_backup.bin -DBLOCK=BYTES -P vendor_ftab.cmake
#
# put writes MAIN at 0x0 and BACKUP a block after it, and the file IMAGE at IMAGE_AT if given;
# check fails unless both tables are there still, byte for byte.

foreach(var MODE PYTHON SIMNAND FLASH MAIN BACKUP BLOCK)
    if(NOT DEFINED ${var})
        message(FATAL_ERROR "vendor_ftab.cmake: ${var} not given")
    endif()
endforeach()

set(i 0)
foreach(file ${MAIN} ${BACKUP})
    math(EXPR off "${i} * ${BLOCK}")
    if(MODE STREQUAL "put")
        execute_process(COMMAND ${PYTHON} -I ${SIMNAND} ${FLASH} write ${off} ${file}
                        RESULT_VARIABLE rc)
    else()
        file(SIZE ${file} len)
        set(got ${FLASH}.ftab${i})
        execute_process(COMMAND ${PYTHON} -I ${SIMNAND} ${FLASH} read ${off} ${len} ${got}
                        RESULT_VARIABLE rc)
        if(rc EQUAL 0)
            execute_process(COMMAND ${CMAKE_COMMAND} -E compare_files ${file} ${got}
                            RESULT_VARIABLE rc)
            file(REMOVE ${got})
        endif()
    endif()
    if(NOT rc EQUAL 0)
        message(FATAL_ERROR "vendor_ftab.cmake: ${MODE} ${file} at ${off}: failed (${rc})")
    endif()
    math(EXPR i "${i} + 1")
endforeach()
if(MODE STREQUAL "put" AND DEFINED IMAGE)
    execute_process(COMMAND ${PYTHON} -I ${SIMNAND} ${FLASH} write ${IMAGE_AT} ${IMAGE}
                    RESULT_VARIABLE rc)
    if(NOT rc EQUAL 0)
        message(FATAL_ERROR "vendor_ftab.cmake: put ${IMAGE} at ${IMAGE_AT}: failed (${rc})")
    endif()
endif()
message("vendor ftab: ${MODE} done")
