/* SPDX-License-Identifier: MIT */
#ifndef BHARAT_LVGL_H
#define BHARAT_LVGL_H

#include <stdint.h>
#include <bharat/uapi/input/input_service.h>

uint32_t bharat_lvgl_now_ms(void);
void bharat_lvgl_wait_ms(uint32_t delay_ms);
void bharat_lvgl_tick_init(void);

/* One line for the system log, which holds up to 127 characters */
void bharat_lvgl_log(const char *format, ...) __attribute__((format(printf, 1, 2)));

/* What the program provides for the pointer and the keyboard. The first takes the oldest
 * events, without waiting, and returns how many. The second is told when one was used. */
int bh_input_client_drain(bh_input_service_event_t *out_events, int max_events);
void bh_lvgl_input_observed(void);

#endif /* BHARAT_LVGL_H */
