/* SPDX-License-Identifier: MIT */
#ifndef BH_SIM_WINDOW_H
#define BH_SIM_WINDOW_H

#include "simulator.h"

/* Shows the opened device until the user closes the window. Returns the exit code. */
int bh_sim_window(const bh_sim_profile_t *profile, bh_sim_scenario_t scenario);

#endif
