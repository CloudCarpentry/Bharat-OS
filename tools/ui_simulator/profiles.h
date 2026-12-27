/* SPDX-License-Identifier: MIT */
#ifndef BH_SIM_PROFILES_H
#define BH_SIM_PROFILES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    BH_SIM_XRGB8888 = 0,
    BH_SIM_RGB565,
    BH_SIM_MONO1, /* drawn by the Tiny UI, without LVGL */
} bh_sim_format_t;

/* A kind of device. The shell never sees it: it only gets the size, shape and pixel format. */
typedef struct {
    const char *name;
    const char *about;
    uint32_t width;
    uint32_t height;
    bh_sim_format_t format;
    bool round;
    bool battery; /* the simulated data has one */
    bool windows; /* the GUI level of its targets: programs with windows, or one screen */
} bh_sim_profile_t;

const bh_sim_profile_t *bh_sim_profiles(size_t *count);
const bh_sim_profile_t *bh_sim_find_profile(const char *name);
const char *bh_sim_format_name(bh_sim_format_t format);

#endif
