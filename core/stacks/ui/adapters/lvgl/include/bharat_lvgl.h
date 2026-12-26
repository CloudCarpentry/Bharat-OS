/* SPDX-License-Identifier: MIT */
#ifndef BHARAT_LVGL_H
#define BHARAT_LVGL_H

#include <stdbool.h>
#include <stdint.h>
#include <bharat/uapi/input/input_service.h>
#include "bharat_display_client.h"
#include "lvgl.h"

uint32_t bharat_lvgl_now_ms(void);
void bharat_lvgl_wait_ms(uint32_t delay_ms);
void bharat_lvgl_tick_init(void);

/* One line for the system log, which holds up to 127 characters */
void bharat_lvgl_log(const char *format, ...) __attribute__((format(printf, 1, 2)));

/* Starts LVGL and opens the window of this program, which becomes the display of LVGL, with
 * a pointer and a keyboard. title and size: as for bh_client_window_open(). NULL if it did
 * not work, and then there is a line in the log. */
const bh_client_window_t *bharat_lvgl_window_open(const char *title, uint32_t width,
                                                  uint32_t height);
/* The objects that Tab and the other keys can reach */
void bharat_lvgl_window_set_group(lv_group_t *group);
/* False once the user has closed the window. The program should then end soon. */
bool bharat_lvgl_window_is_open(void);
/* The main loop of a program with nothing else to do. Returns when the window is closed. */
void bharat_lvgl_window_run(void);

/* The parts that bharat_lvgl_window_open() puts together */
lv_display_t *bharat_lvgl_display_create(const bh_client_window_t *window);
lv_indev_t *bharat_lvgl_pointer_create(void);
lv_indev_t *bharat_lvgl_keyboard_create(void);
/* What the input devices need: the first takes the oldest events of the window, without
 * waiting, and returns how many. The second is told when one was used. */
int bh_input_client_drain(bh_input_service_event_t *out_events, int max_events);
void bh_lvgl_input_observed(void);

#endif /* BHARAT_LVGL_H */
