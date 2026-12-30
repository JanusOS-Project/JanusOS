# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# Window management: how pages stack, switch and go back, which app is in front, and which
# alert goes on top.

janus_add_layer(wm DEPS janus_gui janus_gui_watchface janus_apps janus_runtime janus_datacenter
                janus_osal janus_power janus_trace)
