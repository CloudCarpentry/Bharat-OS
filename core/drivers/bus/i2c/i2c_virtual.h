#ifndef BHARATOS_I2C_VIRTUAL_H
#define BHARATOS_I2C_VIRTUAL_H

#include "i2c_core.h"
#include "i2c_device.h"

/* Virtual I2C controller state. The controller embeds its backend data. */
typedef struct {
    i2c_controller_t base;
    /* device table */
    struct {
        uint16_t addr;
        uint8_t regs[256];
        uint8_t reg_ptr;
        int present;
        int nack_addr;
        int nack_data;
        int partial;
    } devices[8];
    int num_devices;
    int timeout_inject;
    int arbitration_inject;
    int partial_inject;
    int bus_stuck;
    int recovery_ok;
} i2c_virtual_controller_t;

/* Initialize a virtual controller. */
void i2c_virtual_controller_init(i2c_virtual_controller_t *vc, int bus_id, const char *name);

/* Add a device at addr. Returns 0 on success. */
int i2c_virtual_device_add(i2c_virtual_controller_t *vc, uint16_t addr);

/* Inject faults. */
void i2c_virtual_inject_timeout(i2c_virtual_controller_t *vc, int enable);
void i2c_virtual_inject_arbitration(i2c_virtual_controller_t *vc, int enable);
void i2c_virtual_inject_partial(i2c_virtual_controller_t *vc, int enable);
void i2c_virtual_inject_nack_addr(i2c_virtual_controller_t *vc, uint16_t addr, int enable);
void i2c_virtual_inject_nack_data(i2c_virtual_controller_t *vc, uint16_t addr, int enable);
void i2c_virtual_set_recovery(i2c_virtual_controller_t *vc, int ok);

/* Remove a device (simulate disappearance). */
void i2c_virtual_device_remove(i2c_virtual_controller_t *vc, uint16_t addr);

#endif /* BHARATOS_I2C_VIRTUAL_H */