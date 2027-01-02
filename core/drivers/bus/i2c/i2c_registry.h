#ifndef BHARATOS_I2C_REGISTRY_H
#define BHARATOS_I2C_REGISTRY_H

#include "i2c_core.h"

/* Configuration: maximum devices and controllers */
#ifndef BHARAT_I2C_MAX_CONTROLLERS
#define BHARAT_I2C_MAX_CONTROLLERS 16
#endif

#ifndef BHARAT_I2C_MAX_DEVICES
#define BHARAT_I2C_MAX_DEVICES 32
#endif

/* i2c_device_t is defined in i2c_device.h, included via i2c_core.h */

/* Registry state, caller may embed for static builds.
 * Generation counters make stale handles detectable without dynamic memory. */
typedef struct {
    i2c_controller_t *controllers[BHARAT_I2C_MAX_CONTROLLERS];
    uint16_t       gen_controllers[BHARAT_I2C_MAX_CONTROLLERS];

    i2c_device_t   devices[BHARAT_I2C_MAX_DEVICES];
    uint16_t       gen_devices[BHARAT_I2C_MAX_DEVICES];

    int            num_controllers;
    int            num_devices;
    int            device_used[BHARAT_I2C_MAX_DEVICES]; /* 1 = in use */
} i2c_registry_state_t;

/* Initialize (or reset) a registry state provided by the caller.
 * May be a static variable; safe to call multiple times. */
void i2c_registry_init_state(i2c_registry_state_t *state);

/* Public API: use the static g_registry when NULL is passed,
 * or pass your own i2c_registry_state_t for caller-provided storage. */
void i2c_registry_init(void);

/* Register a controller. Returns 0 on success, -1 on error.
 * Validates: ctrl != NULL, ops != NULL, ops->master_xfer != NULL,
 *            bus_id in range, not already registered. */
int i2c_controller_register(i2c_controller_t *ctrl);

/* Unregister a controller. No-op if ctrl is NULL or bus_id out of range.
 * Validation: controller must have no active devices referencing it.
 *              Caller must i2c_device_destroy_all_on_ctrl() first. */
void i2c_controller_unregister(i2c_controller_t *ctrl);

/* Lookup a controller by bus_id. Returns NULL if not found. */
i2c_controller_t *i2c_get_controller(int bus_id);

/* Create a device. Returns device pointer on success, NULL on error.
 * Validates: ctrl != NULL, addr is valid (7-bit or 10-bit as configured),
 *            name != NULL, not a duplicate address on this controller,
 *            device slot available. May use caller-provided storage. */
i2c_device_t *i2c_device_create(i2c_controller_t *ctrl, uint16_t addr, const char *name);

/* Destroy a device. Safe to call with NULL. After destroy, the device
 * slot is marked free for reuse. No lingering references. */
void i2c_device_destroy(i2c_device_t *device);

/* Remove all devices attached to a controller (used before controller unregister). */
void i2c_device_destroy_all_on_ctrl(i2c_controller_t *ctrl);

/* Lookup a device by controller + address. Returns device pointer or NULL. */
i2c_device_t *i2c_device_lookup(i2c_controller_t *ctrl, uint16_t addr);

/* Return 1 if device pointer still refers to a live, registered device slot. */
int i2c_device_is_valid(const i2c_device_t *device);

/* Return 1 if controller is still registered. */
int i2c_controller_is_registered(const i2c_controller_t *ctrl);

/* Validate that an I2C address is a valid 7-bit or 10-bit address.
 * Returns 0 if valid, -1 if invalid. */
int i2c_validate_addr(uint16_t addr);

/* Validate message flags and capabilities against controller.
 * Returns 0 if valid, -1 if unsupported. */
int i2c_validate_msg_flags(i2c_controller_t *ctrl, uint16_t flags);

#endif /* BHARATOS_I2C_REGISTRY_H */