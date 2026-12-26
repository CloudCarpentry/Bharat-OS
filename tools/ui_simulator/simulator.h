/* SPDX-License-Identifier: MIT */
#ifndef BH_SIMULATOR_H
#define BH_SIMULATOR_H

#include "profiles.h"
#include "simulated_data.h"

#include <stdbool.h>
#include <stdint.h>

/* One simulated device. Its clock only moves in bh_sim_run(), so every run gives the same
 * pictures. */

typedef struct {
    uint32_t draws;       /* areas that were sent to the screen */
    uint64_t pixels;      /* pixels in them */
} bh_sim_counters_t;

/* Starts the device, or changes it into another one. width and height of 0 take those of the profile. */
bool bh_sim_open(const bh_sim_profile_t *profile, uint32_t width, uint32_t height, bh_sim_scenario_t scenario);
void bh_sim_run(uint32_t milliseconds);

/* What is on the screen now, as 0x00RRGGBB. The corners of a round screen are black. */
const uint32_t *bh_sim_screen(uint32_t *width, uint32_t *height);
bool bh_sim_capture(const char *path);
bh_sim_counters_t bh_sim_counters(void);

void bh_sim_pointer(int32_t x, int32_t y, bool pressed);
void bh_sim_key(uint32_t lvgl_key, bool pressed);
void bh_sim_wheel(int32_t steps);
/* Presses and releases, with the time that this takes. */
void bh_sim_tap(int32_t x, int32_t y);
void bh_sim_type(uint32_t lvgl_key);

/* Shows a screen by its name, after the start has finished. */
bool bh_sim_show(const char *screen);
extern const char *const bh_sim_screen_names[];

#endif
