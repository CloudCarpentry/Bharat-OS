#ifndef BHARAT_DRIVER_PINCTRL_CORE_H
#define BHARAT_DRIVER_PINCTRL_CORE_H

#include "gpio_core.h"

/*
 * Portable pin controller engine.
 *
 * A pin controller is either standalone or tied to a GPIO controller through
 * gpio_controller_id. When it is tied, alternate-function reservations and pin
 * configuration are checked against GPIO pin ownership so a pin cannot be
 * claimed by both a GPIO user and an alternate-function user.
 *
 * Pinmux tables are board/product data. This core has no hardcoded electrical
 * defaults beyond the safe default helper bh_pinmux_safe_default().
 */

typedef uint32_t bh_pinctrl_id_t;

/* Pin function numbering: 0 is always GPIO, 1..N are alternate functions. */
#define BH_PINMUX_FUNCTION_GPIO 0u

typedef struct {
    uint32_t function;
    bh_gpio_pin_config_t electrical;
} bh_pinmux_config_t;

typedef struct {
    uint32_t pin;
    bh_pinmux_config_t config;
} bh_pinmux_entry_t;

/* Backend operations. apply_electrical is optional if only muxing is needed. */
typedef struct {
    int (*set_function)(void *ctx, uint32_t pin, uint32_t function);
    int (*apply_electrical)(void *ctx, uint32_t pin, const bh_gpio_pin_config_t *cfg);
} bh_pinctrl_ops_t;

typedef struct {
    const char *name;
    void *ctx;
    const bh_pinctrl_ops_t *ops;
    uint32_t num_pins;
    uint32_t num_functions; /* includes GPIO function 0; <= BH_GPIO_MAX_PIN_FUNCTIONS+1 */
    uint32_t capabilities;  /* BH_GPIO_CAP_* electrical capability mask */
    bh_gpio_controller_id_t gpio_controller_id; /* 0 = standalone */
} bh_pinctrl_desc_t;

typedef struct {
    bh_pinctrl_id_t id;
    const char *name;
    uint32_t num_pins;
    uint32_t num_functions;
    uint32_t capabilities;
    bh_gpio_controller_id_t gpio_controller_id;
} bh_pinctrl_info_t;

/* Safe default: GPIO function, no pull, default drive, push-pull. */
bh_pinmux_config_t bh_pinmux_safe_default(void);

/* Legacy driver shim API (existing device registry baseline). */
int pinctrl_core_init(void);
int pinctrl_controller_register(device_desc_t *dev);

int bh_pinctrl_controller_register(const bh_pinctrl_desc_t *desc,
                                   bh_pinctrl_id_t *out_id);
int bh_pinctrl_controller_unregister(bh_pinctrl_id_t pinctrl_id);
int bh_pinctrl_controller_get_info(bh_pinctrl_id_t pinctrl_id,
                                   bh_pinctrl_info_t *out_info);

/*
 * Claim/configure a pin for owner. Function != GPIO reserves the pin as an
 * alternate-function claim. Function == GPIO releases any alternate-function
 * claim and leaves the pin free for GPIO acquisition.
 * On failure the previous configuration is restored; if rollback also fails,
 * the pin is marked faulted and returns -SYS_EIO.
 */
int bh_pinctrl_pin_configure(bh_pinctrl_id_t pinctrl_id, uint32_t pin,
                             bh_gpio_owner_t owner,
                             const bh_pinmux_config_t *config);
/* Release an alternate-function claim; optional electrical reset to safe. */
int bh_pinctrl_pin_release(bh_pinctrl_id_t pinctrl_id, uint32_t pin,
                           bh_gpio_owner_t owner);
int bh_pinctrl_pin_get_config(bh_pinctrl_id_t pinctrl_id, uint32_t pin,
                              bh_pinmux_config_t *out_config);
int bh_pinctrl_pin_is_faulted(bh_pinctrl_id_t pinctrl_id, uint32_t pin,
                              bool *out_faulted);
int bh_pinctrl_apply_table(bh_pinctrl_id_t pinctrl_id, bh_gpio_owner_t owner,
                           const bh_pinmux_entry_t *entries, uint32_t count);

int bh_pinctrl_reset(void);
uint32_t bh_pinctrl_footprint(void);

#endif /* BHARAT_DRIVER_PINCTRL_CORE_H */
