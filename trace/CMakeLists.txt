# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# janus_trace: what is measured while the firmware runs, the user interface's stages (trace/ui.h)
# and the power recorder (trace/power.h). Every file is built; one is empty without its option.

janus_add_layer(trace DEPS janus_osal)
