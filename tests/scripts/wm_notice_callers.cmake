# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Only window management shows the system notice (wm/overlay/notice.h, a header outside every
# layer's include path): no JanusOS object of the firmware outside janus_wm refers to a notice_
# symbol, but the simulator's debug commands (main/sim/sim_cmd.c) and the watch's step tables
# (tests/support/steps/), which show one for the tests. A call through a declaration of the
# caller's own is found as one through the header is.
#   cmake -Dnm=<nm> -Dbuild=<build directory> -P wm_notice_callers.cmake
file(GLOB_RECURSE objects "${build}/modules/janus/*.obj" "${build}/CMakeFiles/app.dir/*.obj")
list(FILTER objects EXCLUDE REGEX "/janus_wm[.]dir/|/CMakeFiles/app[.]dir/sim/sim_cmd[.]c[.]obj$")
list(FILTER objects EXCLUDE REGEX "/CMakeFiles/app[.]dir/.*/tests/support/steps/[^/]+[.]c[.]obj$")
if(NOT objects)
    message(FATAL_ERROR "wm_notice_callers: no objects in ${build}")
endif()
execute_process(COMMAND "${nm}" -A -u ${objects} OUTPUT_VARIABLE uses COMMAND_ERROR_IS_FATAL ANY)
string(REGEX MATCHALL "[^\n]*[ \t]U[ \t]+notice_[A-Za-z0-9_]+" callers "${uses}")
if(callers)
    string(REPLACE ";" "\n" callers "${callers}")
    message(FATAL_ERROR "wm_notice_callers: outside window management:\n${callers}")
endif()
list(LENGTH objects count)
message("wm_notice_callers: ${count} objects outside window management, none calls notice_")
