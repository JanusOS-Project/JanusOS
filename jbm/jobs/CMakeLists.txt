# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# JBM's jobs, one directory each; none calls another.

janus_add_layer(jbm_jobs DEPS janus_jbm_watch janus_jbm_guard janus_boot janus_dfu)
