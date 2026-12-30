// SPDX-License-Identifier: GPL-3.0-only
/*
 * Copyright (c) 2026 Troy Mitchell <me@troy-y.org>
 *
 * The driver of the watch's NAND, its own source, over the fake MPI2: its pins and its clock
 * always there, its device the test's, started when the test says.
 */
#include "sources.h"
#include "under_test.h"

#define pinctrl_apply_state(cfg, state)	       (0)
#define sf32lb_clock_is_ready_dt(spec)	       (true)
#define sf32lb_clock_control_on_dt(spec)       (0)
#define sf32lb_clock_control_get_rate_dt(s, r) (*(r) = MHZ(288), 0)

#undef PINCTRL_DT_INST_DEFINE
#define PINCTRL_DT_INST_DEFINE(inst) BUILD_ASSERT((inst) == 0)
#undef PINCTRL_DT_INST_DEV_CONFIG_GET
#define PINCTRL_DT_INST_DEV_CONFIG_GET(inst) NULL
#undef SF32LB_CLOCK_DT_INST_SPEC_GET
#define SF32LB_CLOCK_DT_INST_SPEC_GET(inst) { 0 }
#undef DEVICE_DT_INST_DEFINE
#define DEVICE_DT_INST_DEFINE(inst, init, pm, d, c, level, prio, a) \
	static struct device_state s_state;                         \
	static const struct device s_dev = {                        \
		.name = "nand",                                     \
		.config = (c),                                      \
		.api = (a),                                         \
		.state = &s_state,                                  \
		.data = (d),                                        \
	}

#include "nand_sf32lb_mpi.c"

int driver_start(const struct device **dev)
{
	memset(&s_nand, 0, sizeof(s_nand));
	*dev = &s_dev;
	return mpi_nand_init(&s_dev);
}
