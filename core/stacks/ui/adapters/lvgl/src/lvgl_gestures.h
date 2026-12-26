/* SPDX-License-Identifier: MIT */
#ifndef BHARAT_LVGL_GESTURES_H
#define BHARAT_LVGL_GESTURES_H

#include "bharat_lvgl.h"

/* What the input adapter found out, for lvgl_gestures.c to tell the objects */

void bh_gestures_init(void);
/* notches: up or to the right is positive */
void bh_gestures_wheel(lv_point_t at, bool sideways, int32_t notches);
void bh_gestures_button(lv_point_t at, uint16_t button);

/* Two fingers: where they are at the beginning, whenever one has moved, and the end */
void bh_gestures_begin(lv_point_t a, lv_point_t b);
void bh_gestures_move(lv_point_t a, lv_point_t b);
void bh_gestures_end(void);

#endif /* BHARAT_LVGL_GESTURES_H */
