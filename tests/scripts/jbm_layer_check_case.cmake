# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# A test of JBM's layer rules (cmake/jbm_layer_check.cmake): a tree of one file that breaks the
# rule CASE names, made in DIR, which the check is to refuse. The tests jbm_layer_check_* expect
# its message (jbm/CMakeLists.txt).
#
#   cmake -DCASE=hal|write|early|jobs|comments -DDIR=<dir> \
#         -P tests/scripts/jbm_layer_check_case.cmake
#
# comments is the one tree the check is to take: what the rules forbid named in comments only.

include(${CMAKE_CURRENT_LIST_DIR}/../../cmake/jbm_layer_check.cmake)

file(REMOVE_RECURSE ${DIR})
if(CASE STREQUAL "hal")
    file(WRITE ${DIR}/front/screen.c "#include \"bf0_hal.h\"\n")
elseif(CASE STREQUAL "write")
    # Named in a comment first, which the check leaves alone; then called
    file(WRITE ${DIR}/session/menu.c
         "/* region_write() is the guard's */\n"
         "int f(void)\n{\n\treturn region_write(0, 0, 0, 0);\n}\n")
elseif(CASE STREQUAL "early")
    # The NAND written raw in PRE_KERNEL_1 by the start, not through the guard (jbm/guard/early.h)
    file(WRITE ${DIR}/start/early_back.c
         "int f(const void *page)\n{\n\treturn nand_early_write(0, page, 2048);\n}\n")
elseif(CASE STREQUAL "unlock")
    # A chip that is only read made one that is written, for the block the guard has not chosen
    file(WRITE ${DIR}/session/menu.c
         "int f(const void *dev)\n{\n\treturn nand_unlock(dev, 7);\n}\n")
elseif(CASE STREQUAL "jobs")
    file(WRITE ${DIR}/jobs/install/install.c "#include \"jbm/jobs/self.h\"\n")
elseif(CASE STREQUAL "comments")
    file(WRITE ${DIR}/session/menu.c
         "/* Not bf0_hal.h, nor hwp_gpio1: region_write() is the guard's */\n"
         "// #include \"jbm/jobs/self.h\"\n#include \"jbm/jobs/install.h\"\n")
else()
    message(FATAL_ERROR "no case ${CASE}")
endif()
jbm_layer_check(${DIR})
message(STATUS "JBM's layer rules hold of ${DIR}")
