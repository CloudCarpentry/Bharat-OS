#ifndef BHARAT_DRIVER_GPIO_DEBOUNCE_H
#define BHARAT_DRIVER_GPIO_DEBOUNCE_H

#include "gpio_core.h"

/*
 * Portable, allocation-free software debounce with optional hardware debounce.
 *
 * Time is an injected 32-bit monotonic tick counter. Comparisons use unsigned
 * subtraction so a counter wraparound between two samples is handled safely.
 * A new raw level never becomes stable before interval_ticks have elapsed since
 * that level was first observed continuously.
 */

typedef struct {
    uint32_t candidate_since;
    uint32_t interval_ticks;
    bh_gpio_controller_id_t controller_id;
    uint32_t pin;
    uint8_t enabled;
    uint8_t initialized;
    uint8_t stable_level;
    uint8_t candidate_level;
    uint8_t pending;
    uint8_t hw_active;
    uint8_t reserved[2];
} bh_gpio_debounce_state_t;

int gpio_debounce_init(void);
int bh_gpio_debounce_reset_all(void);

/* Configure debounce for a pin. The pin must exist on a live controller. */
int bh_gpio_debounce_configure(bh_gpio_controller_id_t controller_id, uint32_t pin,
                               uint32_t interval_ticks, bool enabled);
int bh_gpio_debounce_get_state(bh_gpio_controller_id_t controller_id, uint32_t pin,
                               bh_gpio_debounce_state_t *out_state);
int bh_gpio_debounce_reset(bh_gpio_controller_id_t controller_id, uint32_t pin,
                           bool initial_level);

/*
 * Feed one raw sample at time now.
 * out_stable_level and out_changed are optional. out_changed is true only when
 * the accepted stable level transitions on this call.
 */
int bh_gpio_debounce_feed(bh_gpio_controller_id_t controller_id, uint32_t pin,
                          bool raw_level, uint32_t now, bool *out_stable_level,
                          bool *out_changed);

/* Read the backend raw level through a validated handle and feed it. */
int bh_gpio_debounce_poll(const bh_gpio_handle_t *handle, uint32_t now,
                          bool *out_stable_level, bool *out_changed);

/* Static memory used by the debounce module (bytes). */
uint32_t bh_gpio_debounce_footprint(void);

#endif /* BHARAT_DRIVER_GPIO_DEBOUNCE_H */
