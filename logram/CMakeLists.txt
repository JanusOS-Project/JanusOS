# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# janus_logram: the log RAM, what both programs log, and the last crash, kept across a reset.
# Linked whole, as its log backend and its start are found by section rather than by name.
# Without CONFIG_JANUS_LOGRAM the library is its headers alone, its calls then doing nothing.

if(CONFIG_JANUS_LOGRAM)
    # osal's watchdog and fatal error handler, which it registers with
    janus_add_layer(logram WHOLE_ARCHIVE
                    PRIVATE_DEPS janus_osal zephyr_interface kernel)
else()
    janus_add_layer(logram SRC_DIRS include)
endif()
