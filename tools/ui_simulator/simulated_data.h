/* SPDX-License-Identifier: MIT */
#ifndef BH_SIM_DATA_H
#define BH_SIM_DATA_H

#include <stdbool.h>

/* Made-up data for the shell. It is always marked as BH_SHELL_DATA_SIMULATED. */
typedef enum {
    BH_SIM_NORMAL = 0,
    BH_SIM_DEGRADED,    /* a warning during the start, and devices with problems */
    BH_SIM_FAILED,      /* the start stops with an error */
    BH_SIM_UNAVAILABLE, /* no service answers: nothing is known */
    BH_SIM_FULL_LOG,    /* as many and as long boot events as there is room for */
    BH_SIM_SCENARIO_COUNT
} bh_sim_scenario_t;

extern const char *const bh_sim_scenario_names[BH_SIM_SCENARIO_COUNT];

/* Restarts the made-up system at the current LVGL time. */
void bh_sim_data_start(bh_sim_scenario_t scenario, bool battery);

#endif
