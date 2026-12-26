/* SPDX-License-Identifier: MIT */
#ifndef BHARAT_LVGL_H
#define BHARAT_LVGL_H

#include <stdint.h>

uint32_t bharat_lvgl_now_ms(void);
void bharat_lvgl_wait_ms(uint32_t delay_ms);
void bharat_lvgl_tick_init(void);

/* One line for the system log, which holds up to 127 characters */
void bharat_lvgl_log(const char *format, ...) __attribute__((format(printf, 1, 2)));

#endif /* BHARAT_LVGL_H */
