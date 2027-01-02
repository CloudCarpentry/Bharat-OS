#ifndef BHARATOS_I2C_CORE_H
#define BHARATOS_I2C_CORE_H

#include "i2c_msg.h"
#include "i2c_device.h"

typedef struct i2c_controller_ops {
    int (*master_xfer)(struct i2c_controller *ctrl, i2c_msg_t *msgs, int num);
    uint32_t (*functionality)(struct i2c_controller *ctrl);
    int (*recover_bus)(struct i2c_controller *ctrl);
} i2c_controller_ops_t;

typedef struct i2c_controller {
    int bus_id;
    char name[32];
    const i2c_controller_ops_t *ops;
    void *dev_data;
    int removed; /* set by i2c_controller_unregister */
} i2c_controller_t;

/* Error codes (negative return values) */
#define I2C_OK 0
#define I2C_ERR_INVALID_ARG -1
#define I2C_ERR_UNSUPPORTED -2
#define I2C_ERR_NODEV -3
#define I2C_ERR_NACK_ADDR -4
#define I2C_ERR_NACK_DATA -5
#define I2C_ERR_BUSY -6
#define I2C_ERR_ARBITRATION -7
#define I2C_ERR_TIMEOUT -8
#define I2C_ERR_PARTIAL -9
#define I2C_ERR_BUS_STUCK -10

/* Concurrency contract: callers must serialize access to controllers and devices.
 * The core does not take internal locks; host tests may call from one thread. */

int i2c_controller_register(i2c_controller_t *ctrl);
void i2c_controller_unregister(i2c_controller_t *ctrl);

/* Validate a complete transaction before submitting any part to backend.
 * Returns 0 if valid, -1 if invalid. */
int i2c_transfer_validate(i2c_controller_t *ctrl, i2c_msg_t *msgs, int num);

/* Transfer num messages. Returns 0 on success, negative error code on failure. */
int i2c_transfer(i2c_controller_t *ctrl, i2c_msg_t *msgs, int num);

/* Optional bus recovery. Returns 0 on success, -1 if unsupported or failed. */
int i2c_bus_recover(i2c_controller_t *ctrl);

/* Send count bytes. Returns 0 on success, -1 on error. count must be >= 0. */
int i2c_master_send(i2c_device_t *client, const char *buf, int count);

/* Receive count bytes. Returns 0 on success, -1 on error. count must be >= 0. */
int i2c_master_recv(i2c_device_t *client, char *buf, int count);

#endif /* BHARATOS_I2C_CORE_H */