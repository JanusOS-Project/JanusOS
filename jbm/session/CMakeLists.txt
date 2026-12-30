# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
#
# JBM's session: the menu, the order of the jobs, the view and the answers (session.h, view.h),
# the restore's thread.

janus_add_layer(jbm_session DEPS janus_jbm_jobs janus_jbm_watch janus_jbm_guard janus_boot janus_dfu
                janus_link)
