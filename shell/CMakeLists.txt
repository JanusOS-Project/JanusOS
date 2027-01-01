# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# janus_shell: a development build's command line on the web page's link: Zephyr's shell, its
# dummy backend run a line at a time (CONFIG_JANUS_SHELL). It depends on dfu: the lines come and
# go over dfu's protocol, and shell_link.c gives the protocol its struct dfu_shell. Linked whole,
# as its commands are found by section rather than by name. Without the option the library is
# its header alone, which says there is no shell.

if(CONFIG_JANUS_SHELL)
    janus_add_layer(shell WHOLE_ARCHIVE EXCLUDE "^cmd_lcd\\.c$" DEPS janus_dfu janus_drivers
                    PRIVATE_DEPS janus_osal zephyr_interface kernel)
    if(CONFIG_DISPLAY_ILI8688F OR CONFIG_DISPLAY_FT2308 OR CONFIG_DISPLAY_SH8603)
        target_sources(janus_shell PRIVATE cmd_lcd.c)
    endif()
    # mem's heap and stacks are osal's, and LVGL's pool
    if(CONFIG_LVGL)
        target_link_libraries(janus_shell PRIVATE janus_lvgl)
    endif()
else()
    janus_add_layer(shell SRC_DIRS include DEPS janus_dfu)
endif()
