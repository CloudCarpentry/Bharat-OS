/* SPDX-License-Identifier: MIT */
#include "profiles.h"

#include <string.h>

static const bh_sim_profile_t profiles[] = {
    {"desktop", "Desktop monitor", 1920, 1080, BH_SIM_XRGB8888, false, false, true},
    {"qemu", "The size of the QEMU desktop targets", 1024, 768, BH_SIM_XRGB8888, false, false, true},
    {"mobile", "Phone, upright", 720, 1280, BH_SIM_XRGB8888, false, true, false},
    {"wearable", "Round watch", 240, 240, BH_SIM_RGB565, true, true, false},
    {"industrial", "Machine panel", 800, 480, BH_SIM_RGB565, false, false, false},
    {"automotive", "Wide car display", 1280, 480, BH_SIM_XRGB8888, false, true, false},
    {"tiny", "Small OLED, drawn by the Tiny UI", 128, 64, BH_SIM_MONO1, false, false, false},
};

const bh_sim_profile_t *bh_sim_profiles(size_t *count) {
    *count = sizeof(profiles) / sizeof(profiles[0]);
    return profiles;
}

const bh_sim_profile_t *bh_sim_find_profile(const char *name) {
    for (size_t i = 0; i < sizeof(profiles) / sizeof(profiles[0]); ++i) {
        if (strcmp(profiles[i].name, name) == 0) return &profiles[i];
    }
    return NULL;
}

const char *bh_sim_format_name(bh_sim_format_t format) {
    static const char *const names[] = {"XRGB8888", "RGB565", "MONO1"};
    return names[format];
}
