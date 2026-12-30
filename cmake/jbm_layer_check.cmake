# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# JBM's layer rules, checked on its sources at configure time (jbm/CMakeLists.txt), a rule broken
# failing the configuration:
#
#   hal     no layer reaches the chip past the drivers: no bf0_hal.h, register.h or hwp_
#   write   the flash is written only by jbm/jobs/ and jbm/guard/: none of the region_*,
#           flash_area_*, boot/ and early NAND calls that write it, or let it be written, is
#           called anywhere else
#   jobs    no job includes another's header: jbm/jobs/<a>/ includes jbm/jobs/<b>.h only for b = a
#
# Comments are left out of what is matched: they may name what the code may not call.
#
# Included, it defines jbm_layer_check(<dir>). As a script, it checks the directory it is given,
# for the tests of the rules themselves (jbm_layer_check_*):
#
#   cmake -DJBM_DIR=<dir> -P cmake/jbm_layer_check.cmake

set(JBM_LAYER_WRITES region_write region_erase region_restore_write region_restore_erase
    flash_area_write flash_area_erase boot_rec_append ftab_write ftab_install nand_early_write
    nand_early_erase nand_unlock nand_early_unlock slots_run slots_copy_a slots_mend_a)

# The text of a C file without its comments, each line kept where it was
function(jbm_layer_strip_comments text out)
    # Block comments one at a time, shortest first; a line comment to its end
    string(REGEX REPLACE "/\\*([^*]|\\*+[^*/])*\\*+/" "" text "${text}")
    string(REGEX REPLACE "//[^\n]*" "" text "${text}")
    set(${out} "${text}" PARENT_SCOPE)
endfunction()

function(jbm_layer_check dir)
    file(GLOB_RECURSE files RELATIVE ${dir} ${dir}/*.c ${dir}/*.h)
    set(broken)
    foreach(rel ${files})
        file(READ ${dir}/${rel} text)
        jbm_layer_strip_comments("${text}" code)

        if(code MATCHES "bf0_hal\\.h|[\"</]register\\.h|hwp_")
            list(APPEND broken "${rel}: reaches the chip past the drivers (${CMAKE_MATCH_0})")
        endif()

        if(NOT rel MATCHES "^(jobs|guard)/")
            foreach(fn ${JBM_LAYER_WRITES})
                if(code MATCHES "(^|[^A-Za-z0-9_])${fn}[ \t\n]*\\(")
                    list(APPEND broken "${rel}: writes the flash (${fn}) outside jobs/ and guard/")
                endif()
            endforeach()
        endif()

        if(rel MATCHES "^jobs/([^/]+)/")
            set(own ${CMAKE_MATCH_1})
            string(REGEX MATCHALL "#[ \t]*include[ \t]*[\"<]jbm/jobs/[^\">]+\\.h" incs "${code}")
            foreach(inc ${incs})
                string(REGEX REPLACE ".*jbm/jobs/([^\">]+)\\.h" "\\1" job "${inc}")
                if(NOT job STREQUAL own)
                    list(APPEND broken "${rel}: job ${own} includes job ${job}'s header")
                endif()
            endforeach()
        endif()
    endforeach()
    if(broken)
        list(JOIN broken "\n  " msg)
        message(FATAL_ERROR "JBM's layer rules (cmake/jbm_layer_check.cmake):\n  ${msg}")
    endif()
endfunction()

if(CMAKE_SCRIPT_MODE_FILE STREQUAL CMAKE_CURRENT_LIST_FILE)
    if(NOT JBM_DIR)
        message(FATAL_ERROR "usage: cmake -DJBM_DIR=<dir> -P jbm_layer_check.cmake")
    endif()
    jbm_layer_check(${JBM_DIR})
endif()
