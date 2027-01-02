#ifndef BHARAT_THEJAS32_I2C_ADAPTER_H
#define BHARAT_THEJAS32_I2C_ADAPTER_H

#include "i2c_core.h"
#include "i2c_device.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Injectable hardware access operations for register MMIO. */
typedef struct thejas32_i2c_hw_ops {
    uint32_t (*read_reg)(void *ctx, uintptr_t base, uint32_t off);
    void (*write_reg)(void *ctx, uintptr_t base, uint32_t off, uint32_t val);
    uint32_t (*now_ms)(void *ctx);
} thejas32_i2c_hw_ops_t;

/* Backend state for a THEJAS32 I2C controller. */
typedef struct thejas32_i2c_backend {
    uintptr_t base;
    uint32_t sys_clk_hz;
    uint32_t bus_hz;
    void *hw_ctx;
    const thejas32_i2c_hw_ops_t *hw_ops;
    i2c_controller_t controller; /* embeds the generic controller */
} thejas32_i2c_backend_t;

/* Initialize a THEJAS32 I2C backend and register it with the generic framework.
 * Returns 0 on success, -1 on error. */
int thejas32_i2c_backend_init(thejas32_i2c_backend_t *backend,
                             int bus_id,
                             const char *name,
                             uintptr_t base,
                             uint32_t sys_clk_hz,
                             uint32_t bus_hz,
                             void *hw_ctx,
                             const thejas32_i2c_hw_ops_t *hw_ops);

/* Unregister and clean up a THEJAS32 I2C backend. */
void thejas32_i2c_backend_deinit(thejas32_i2c_backend_t *backend);

/* Generic controller ops (exposed for direct use if needed). */
int thejas32_i2c_master_xfer(i2c_controller_t *ctrl, i2c_msg_t *msgs, int num);
uint32_t thejas32_i2c_functionality(i2c_controller_t *ctrl);
int thejas32_i2c_recover_bus(i2c_controller_t *ctrl);

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_THEJAS32_I2C_ADAPTER_H */