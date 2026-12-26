/* SPDX-License-Identifier: MIT */
#include "shell_layout.h"

#define WATCH_BELOW 320U
#define PANEL_BELOW 1000U
#define LARGE_FROM 1600U

bh_shell_layout_t bh_shell_layout_for(uint32_t width, uint32_t height, bool round) {
    const uint32_t shorter = width < height ? width : height;
    bh_shell_layout_t layout = {.kind = BH_LAYOUT_DESKTOP, .tile_columns = 6, .rail_width = width < LARGE_FROM ? 200 : 260};

    if (shorter < WATCH_BELOW) {
        layout = (bh_shell_layout_t){.kind = BH_LAYOUT_WATCH, .tile_columns = 1, .side_margin = 8, .end_margin = 8};
    } else if (height > width) {
        layout = (bh_shell_layout_t){.kind = BH_LAYOUT_PHONE, .tile_columns = 3, .side_margin = 8};
    } else if (width >= 2U * height) {
        layout = (bh_shell_layout_t){.kind = BH_LAYOUT_CAR, .tile_columns = 2, .rail_width = 104};
    } else if (width < PANEL_BELOW) {
        layout = (bh_shell_layout_t){.kind = BH_LAYOUT_PANEL, .tile_columns = 3, .rail_width = 72};
    }
    if (round) {
        layout.side_margin = (uint16_t)(width / 8U);
        layout.end_margin = (uint16_t)(height / 6U);
    }
    return layout;
}

const char *bh_layout_name(bh_layout_kind_t kind) {
    static const char *const names[] = {"Watch", "Phone", "Panel", "Car", "Desktop"};
    return (uint32_t)kind < sizeof(names) / sizeof(names[0]) ? names[kind] : "Unknown";
}
