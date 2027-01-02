#ifndef BHARAT_DRIVER_GPIO_INTERNAL_H
#define BHARAT_DRIVER_GPIO_INTERNAL_H

#include "gpio_core.h"

/* Internal cross-module helpers. Not part of the public GPIO contract. */

typedef enum {
    BH_GPIO_PIN_FREE = 0,
    BH_GPIO_PIN_OWNED_GPIO = 1,
    BH_GPIO_PIN_OWNED_ALT = 2,
    BH_GPIO_PIN_FAULTED = 3
} bh_gpio_pin_state_kind_t;

/* Snapshot of one pin record. */
typedef struct {
    uint32_t state;
    uint32_t owner;
    uint32_t generation;
    uint32_t irq_triggers;
    bool irq_enabled;
    bh_gpio_dir_t dir;
    bool active_low;
    bh_gpio_pin_config_t cfg;
} bh_gpio_pin_snapshot_t;

/* Returns 0 and fills snapshot for a live controller/pin, else negative. */
int bh_gpio_internal_pin_snapshot(bh_gpio_controller_id_t controller_id, uint32_t pin,
                                  bh_gpio_pin_snapshot_t *out);
/* Resolve the controller slot index for a live controller id. */
int bh_gpio_internal_controller_slot(bh_gpio_controller_id_t controller_id,
                                     uint32_t *out_slot);
int bh_gpio_internal_pin_in_range(bh_gpio_controller_id_t controller_id, uint32_t pin);
int bh_gpio_internal_pin_state(bh_gpio_controller_id_t controller_id, uint32_t pin,
                               uint32_t *out_state, uint32_t *out_owner,
                               uint32_t *out_generation);
/* Reserve a pin for a pinctrl alternate-function owner. */
int bh_gpio_internal_claim_alt(bh_gpio_controller_id_t controller_id, uint32_t pin,
                               bh_gpio_owner_t owner, uint32_t *out_generation);
/* Release an alternate-function reservation owned by owner. */
int bh_gpio_internal_release_alt(bh_gpio_controller_id_t controller_id, uint32_t pin,
                                 bh_gpio_owner_t owner);
/* Mark a pin record faulted (pinctrl rollback could not be guaranteed). */
int bh_gpio_internal_mark_faulted(bh_gpio_controller_id_t controller_id, uint32_t pin);
int bh_gpio_internal_clear_fault(bh_gpio_controller_id_t controller_id, uint32_t pin,
                                 bh_gpio_owner_t owner);
/* Read the controller capability mask. */
int bh_gpio_internal_capabilities(bh_gpio_controller_id_t controller_id,
                                  uint32_t *out_caps);
/* Read the controller pin count. */
int bh_gpio_internal_num_pins(bh_gpio_controller_id_t controller_id,
                              uint32_t *out_num_pins);
/* Try the optional hardware debounce operation. *out_hw is true when the
 * backend accepted it; otherwise the caller uses the software engine. */
int bh_gpio_internal_try_hw_debounce(bh_gpio_controller_id_t controller_id,
                                     uint32_t pin, uint32_t interval_ticks,
                                     bool enable, bool *out_hw);

#endif /* BHARAT_DRIVER_GPIO_INTERNAL_H */
