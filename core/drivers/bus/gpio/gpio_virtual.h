#ifndef BHARAT_DRIVER_GPIO_VIRTUAL_H
#define BHARAT_DRIVER_GPIO_VIRTUAL_H

#include "gpio_core.h"
#include "pinctrl_core.h"

/*
 * Reusable virtual GPIO controller and linked virtual pinctrl backend.
 *
 * The caller owns the bh_gpio_virtual_t instance (static storage, no heap).
 * The backend supports input/output simulation, signal transitions, button
 * bounce, IRQ bursts, configuration failures, disappearance, unsupported
 * configurations and event queue saturation.
 */

typedef struct {
    uint32_t num_pins;
    uint32_t capabilities;      /* 0 = default full feature mask */
    uint32_t initial_input_mask;
    uint32_t initial_output_mask;
} bh_gpio_virtual_config_t;

typedef struct bh_gpio_virtual {
    bh_gpio_virtual_config_t cfg;
    bh_gpio_controller_id_t controller_id;
    bool registered;
    bool disappeared;
    uint32_t input_levels;
    uint32_t output_levels;
    uint32_t direction_mask;    /* 1 = output */
    uint32_t pull_up_mask;
    uint32_t pull_down_mask;
    uint32_t hiz_mask;
    uint32_t open_drain_mask;
    uint32_t active_low_mask;
    uint32_t irq_triggers[BH_GPIO_VIRTUAL_MAX_PINS];
    uint32_t hw_debounce_ticks[BH_GPIO_VIRTUAL_MAX_PINS];
    uint32_t unsupported_electrical_mask;
    uint32_t fail_direction_mask;
    uint32_t fail_electrical_mask;
    uint32_t fail_electrical_once_mask;
    bool rollback_fail;
    bool pinctrl_rollback_fail;
    uint32_t fail_function_mask;
    uint32_t fail_pinctrl_electrical_once_mask;
    uint32_t pinctrl_functions[BH_GPIO_VIRTUAL_MAX_PINS];
    uint32_t backend_calls;     /* GPIO ops invoked */
    uint32_t pinctrl_calls;     /* pinctrl ops invoked */
} bh_gpio_virtual_t;

/* Pinctrl backend bound to bh_gpio_virtual_t; use as desc.ops. */
extern const bh_pinctrl_ops_t bh_gpio_virtual_pinctrl_ops;

int bh_gpio_virtual_init(bh_gpio_virtual_t *v, const bh_gpio_virtual_config_t *cfg);
int bh_gpio_virtual_register(bh_gpio_virtual_t *v,
                             bh_gpio_controller_id_t *out_controller_id);
int bh_gpio_virtual_unregister(bh_gpio_virtual_t *v);

/* Drive an input pin transition at the injected tick and raise IRQ events for
 * enabled triggers. */
int bh_gpio_virtual_set_input_at(bh_gpio_virtual_t *v, uint32_t pin, bool level,
                                 uint32_t tick);
int bh_gpio_virtual_get_input(const bh_gpio_virtual_t *v, uint32_t pin,
                              bool *out_level);
int bh_gpio_virtual_get_output(const bh_gpio_virtual_t *v, uint32_t pin,
                               bool *out_raw_level);
int bh_gpio_virtual_get_direction(const bh_gpio_virtual_t *v, uint32_t pin,
                                  bh_gpio_dir_t *out_dir);

/* Generate a bounded bounce sequence that ends at end_level. */
int bh_gpio_virtual_simulate_bounce(bh_gpio_virtual_t *v, uint32_t pin,
                                    bool end_level, uint32_t bounce_count,
                                    uint32_t spacing_ticks, uint32_t *tick_io);
/* Emit count interrupt notifications for a pin (bounded by count). */
int bh_gpio_virtual_irq_burst(bh_gpio_virtual_t *v, uint32_t pin, uint32_t trigger,
                              uint32_t count, uint32_t spacing_ticks,
                              uint32_t start_tick);

int bh_gpio_virtual_set_disappeared(bh_gpio_virtual_t *v, bool disappeared);
/* Clear one-shot configuration failures (used by tests between scenarios). */
int bh_gpio_virtual_clear_injected_faults(bh_gpio_virtual_t *v);

#endif /* BHARAT_DRIVER_GPIO_VIRTUAL_H */
