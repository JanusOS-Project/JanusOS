# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# cmake -DNM=<nm> -DLIB=<library> -P no_globals.cmake
#
# Fails if the library defines a variable that lives in memory, initialized or not, as nm
# lists them: types b, B, d, D, C and the small-data g, G, s, S.

execute_process(COMMAND ${NM} --defined-only ${LIB} OUTPUT_VARIABLE symbols RESULT_VARIABLE rc)
if(NOT rc EQUAL 0)
    message(FATAL_ERROR "${NM} failed on ${LIB}")
endif()
string(REGEX MATCHALL "[0-9a-fA-F]+ [bBdDCgGsS] [^\n]+" globals "${symbols}")
if(globals)
    message(FATAL_ERROR "the sdk may have no global variables, ${LIB} has: ${globals}")
endif()
