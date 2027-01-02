#ifndef BHARAT_DRIVER_GPIO_CORE_H
#define BHARAT_DRIVER_GPIO_CORE_H

#include "../../include/driver_core.h"
#include "gpio_config.h"
#include <stdint.h>
#include <stdbool.h>

/*
 * Bharat-OS portable GPIO controller and pin ownership API.
 *
 * Error status values are negative sys_errno codes (0 = success):
 *   -SYS_EINVAL  invalid argument or pin number
 *   -SYS_ENODEV  controller does not exist or was removed
 *   -SYS_ENOSPC  registry, pin or subscription capacity reached
 *   -SYS_EBUSY   pin is already acquired or configured for another user
 *   -SYS_EPERM   handle does not belong to the current pin owner
 *   -SYS_ENOENT  stale handle, released pin or inactive subscription
 *   -SYS_ENOSYS  backend or controller does not support the operation
 *   -SYS_EIO     backend hardware/configuration failure
 *
 * Owner identifiers are opaque numeric tokens. Internal pin ownership rejects
 * conflicting driver use. It is NOT a kernel capability. The caller must
 * authorize the capability before it calls this framework.
 */

typedef uint32_t bh_gpio_controller_id_t;
typedef uint32_t bh_gpio_owner_t;

typedef enum {
    BH_GPIO_DIR_INPUT = 0,
    BH_GPIO_DIR_OUTPUT = 1
} bh_gpio_dir_t;

typedef enum {
    BH_GPIO_PULL_NONE = 0,
    BH_GPIO_PULL_UP,
    BH_GPIO_PULL_DOWN,
    BH_GPIO_PULL_HIZ
} bh_gpio_pull_t;

typedef enum {
    BH_GPIO_DRIVE_DEFAULT = 0,
    BH_GPIO_DRIVE_LOW,
    BH_GPIO_DRIVE_MEDIUM,
    BH_GPIO_DRIVE_HIGH
} bh_gpio_drive_t;

/* Interrupt trigger bits (shared by pin IRQ configuration and events). */
#define BH_GPIO_TRIGGER_RISING    (1u << 0)
#define BH_GPIO_TRIGGER_FALLING   (1u << 1)
#define BH_GPIO_TRIGGER_LEVEL_HIGH (1u << 2)
#define BH_GPIO_TRIGGER_LEVEL_LOW (1u << 3)

/* Controller capability bits. */
#define BH_GPIO_CAP_INPUT         (1u << 0)
#define BH_GPIO_CAP_OUTPUT        (1u << 1)
#define BH_GPIO_CAP_PULL_UP       (1u << 2)
#define BH_GPIO_CAP_PULL_DOWN     (1u << 3)
#define BH_GPIO_CAP_HIZ           (1u << 4)
#define BH_GPIO_CAP_OPEN_DRAIN    (1u << 5)
#define BH_GPIO_CAP_DRIVE_STRENGTH (1u << 6)
#define BH_GPIO_CAP_HW_DEBOUNCE   (1u << 7)
#define BH_GPIO_CAP_IRQ_EDGE      (1u << 8)
#define BH_GPIO_CAP_IRQ_LEVEL     (1u << 9)
#define BH_GPIO_CAP_SAFE_RESTORE  (1u << 10)

/* Electrical configuration of one pin. */
typedef struct {
    bh_gpio_pull_t pull;
    bh_gpio_drive_t drive;
    bool open_drain;
    bool active_low;
} bh_gpio_pin_config_t;

/* Generation-aware pin handle. */
typedef struct {
    bh_gpio_controller_id_t controller_id;
    uint32_t pin;
    uint32_t generation;
    bh_gpio_owner_t owner;
} bh_gpio_handle_t;

/* Backend operations. Optional entries may be NULL. All run in thread context
 * except where noted; the event engine has its own interrupt-facing entry. */
typedef struct {
    int (*set_direction)(void *ctx, uint32_t pin, bh_gpio_dir_t dir);
    int (*read_raw)(void *ctx, uint32_t pin, uint32_t *level_out);
    int (*write_raw)(void *ctx, uint32_t pin, uint32_t level);
    /* Apply electrical configuration (pull, drive, open-drain, ...). */
    int (*apply_electrical)(void *ctx, uint32_t pin, const bh_gpio_pin_config_t *cfg);
    /* Restore a safe default pin state (input, no pull, high impedance). */
    int (*restore_safe)(void *ctx, uint32_t pin);
    /* Program interrupt trigger mask and enable state for a pin. */
    int (*set_irq)(void *ctx, uint32_t pin, uint32_t trigger_mask, bool enable);
    /* Optional hardware debounce support. */
    int (*set_debounce)(void *ctx, uint32_t pin, uint32_t interval_ticks, bool enable);
} bh_gpio_controller_ops_t;

typedef struct {
    const char *name;
    void *ctx;
    const bh_gpio_controller_ops_t *ops;
    uint32_t num_pins;
    uint32_t capabilities;
} bh_gpio_controller_desc_t;

typedef struct {
    bh_gpio_controller_id_t controller_id;
    const char *name;
    uint32_t num_pins;
    uint32_t capabilities;
    uint32_t owned_pins;
} bh_gpio_controller_info_t;

/* Clear all framework state (boot or host-test reset). */
int bh_gpio_core_reset(void);

/* Legacy driver shim API (kept for the existing device registry baseline). */
int gpio_core_init(void);
int gpio_controller_register(device_desc_t *dev);

/* Production controller and pin API. */
int gpio_core_init(void);
int bh_gpio_controller_register(const bh_gpio_controller_desc_t *desc,
                                bh_gpio_controller_id_t *out_id);
int bh_gpio_controller_unregister(bh_gpio_controller_id_t controller_id);
int bh_gpio_controller_get_info(bh_gpio_controller_id_t controller_id,
                                bh_gpio_controller_info_t *out_info);
int bh_gpio_controller_get_capabilities(bh_gpio_controller_id_t controller_id,
                                        uint32_t *out_caps);
int bh_gpio_controller_count(uint32_t *out_active, uint32_t *out_capacity);

int bh_gpio_pin_is_available(bh_gpio_controller_id_t controller_id, uint32_t pin,
                             bool *out_available);

/* Acquire a pin for an owner. cfg may be NULL for defaults (input, no pull). */
int bh_gpio_pin_acquire(bh_gpio_controller_id_t controller_id, uint32_t pin,
                        bh_gpio_owner_t owner, const bh_gpio_pin_config_t *cfg,
                        bh_gpio_handle_t *out_handle);
/* Release the pin, bump its generation and invalidate the handle. */
int bh_gpio_pin_release(bh_gpio_handle_t *handle);
int bh_gpio_pin_set_direction(const bh_gpio_handle_t *handle, bh_gpio_dir_t dir);
int bh_gpio_pin_read(const bh_gpio_handle_t *handle, bool *out_logical_level);
int bh_gpio_pin_write(const bh_gpio_handle_t *handle, bool logical_level);
/* Set direction to output and drive the initial logical state safely. */
int bh_gpio_pin_init_output(const bh_gpio_handle_t *handle, bool initial_logical_level);
int bh_gpio_pin_set_config(const bh_gpio_handle_t *handle,
                           const bh_gpio_pin_config_t *cfg);
int bh_gpio_pin_get_config(const bh_gpio_handle_t *handle, bh_gpio_pin_config_t *out_cfg);
int bh_gpio_pin_set_irq(const bh_gpio_handle_t *handle, uint32_t trigger_mask,
                        bool enable);
int bh_gpio_pin_get_generation(bh_gpio_controller_id_t controller_id, uint32_t pin,
                               uint32_t *out_generation);
/* True when the handle still refers to the live ownership record. */
int bh_gpio_handle_is_valid(const bh_gpio_handle_t *handle, bool *out_valid);
/* Static memory report: total bytes, bytes per controller and bytes per pin. */
int bh_gpio_core_get_footprint(uint32_t *out_total, uint32_t *out_per_controller,
                               uint32_t *out_per_pin);

#endif /* BHARAT_DRIVER_GPIO_CORE_H */
