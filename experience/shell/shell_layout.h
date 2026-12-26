/* SPDX-License-Identifier: MIT */
#ifndef BHARAT_SHELL_LAYOUT_H
#define BHARAT_SHELL_LAYOUT_H

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    BH_LAYOUT_WATCH = 0, /* one column, no bars */
    BH_LAYOUT_PHONE,     /* bar with the screens at the bottom */
    BH_LAYOUT_PANEL,     /* small and wide: rail with icons on the left */
    BH_LAYOUT_CAR,       /* at least twice as wide as high: rail with icons, gauges */
    BH_LAYOUT_DESKTOP,   /* rail with icons and names */
} bh_layout_kind_t;

typedef struct {
    bh_layout_kind_t kind;
    uint8_t tile_columns;
    uint16_t side_margin; /* keeps a round screen readable */
    uint16_t end_margin;  /* the same above and below */
    uint16_t rail_width;  /* 0 without a rail */
} bh_shell_layout_t;

/* Depends only on the size and shape of the screen, never on the kind of device. */
bh_shell_layout_t bh_shell_layout_for(uint32_t width, uint32_t height, bool round);
const char *bh_layout_name(bh_layout_kind_t kind);

#endif
