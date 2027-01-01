# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# janus_boot: what JBM and JanusOS share about booting, and the SF32LB52's ftab
# (CONFIG_JANUS_BOOT_FTAB), its table of Janus made from the devicetree (cmake/janus_ftab.cmake),
# with what is found through it.

janus_add_layer(boot EXCLUDE "^(ftab|jbm)\\.c$" DEPS janus_drivers PRIVATE_DEPS zephyr_interface kernel)
if(CONFIG_JANUS_BOOT_FTAB)
    target_sources(janus_boot PRIVATE ftab.c jbm.c)
    janus_ftab_generate(janus_boot)
endif()
