# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# The Bluetooth controllers Zephyr has no driver for: QEMU's, a program of the host.

if(CONFIG_BLUETOOTH_SIM_HCI)
    zephyr_library_named(janus_bluetooth_sim_hci)
    zephyr_library_sources(hci_sim_semihost.c)
endif()
