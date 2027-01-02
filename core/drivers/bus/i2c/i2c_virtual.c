#include "i2c_virtual.h"
#include <stddef.h>

static int virtual_master_xfer(i2c_controller_t *ctrl, i2c_msg_t *msgs, int num);
static uint32_t virtual_functionality(i2c_controller_t *ctrl);
static int virtual_recover(i2c_controller_t *ctrl);

static int find_dev(i2c_virtual_controller_t *vc, uint16_t addr) {
    int i;
    if (!vc) return -1;
    for (i = 0; i < vc->num_devices; i++) {
        if (vc->devices[i].addr == addr) return i;
    }
    return -1;
}

static int virtual_master_xfer(i2c_controller_t *ctrl, i2c_msg_t *msgs, int num) {
    i2c_virtual_controller_t *vc = (i2c_virtual_controller_t *)ctrl->dev_data;
    int m;
    if (!vc) return I2C_ERR_INVALID_ARG;
    if (vc->timeout_inject) return I2C_ERR_TIMEOUT;
    if (vc->arbitration_inject) return I2C_ERR_ARBITRATION;
    if (vc->bus_stuck) return I2C_ERR_BUS_STUCK;

    for (m = 0; m < num; m++) {
        int idx;
        i2c_msg_t *msg;
        if (!msgs) return I2C_ERR_INVALID_ARG;
        msg = &msgs[m];
        if (!msg) return I2C_ERR_INVALID_ARG;
        idx = find_dev(vc, msg->addr);
        if (idx < 0 || !vc->devices[idx].present) return I2C_ERR_NACK_ADDR;
        if (vc->devices[idx].nack_addr) return I2C_ERR_NACK_ADDR;
        if (msg->flags & I2C_M_RD) {
            uint16_t i;
            for (i = 0; i < msg->len; i++) {
                if (msg->buf) msg->buf[i] = vc->devices[idx].regs[vc->devices[idx].reg_ptr];
                vc->devices[idx].reg_ptr++;
            }
        } else {
            if (msg->len > 0 && msg->buf) {
                uint8_t reg = msg->buf[0];
                uint16_t i;
                vc->devices[idx].reg_ptr = reg;
                for (i = 1; i < msg->len; i++) {
                    vc->devices[idx].regs[(uint8_t)(reg + (i - 1))] = msg->buf[i];
                }
            }
            if (vc->devices[idx].nack_data) return I2C_ERR_NACK_DATA;
        }
        if (vc->partial_inject) {
            vc->partial_inject = 0;
            return I2C_ERR_PARTIAL;
        }
    }
    return 0;
}

static uint32_t virtual_functionality(i2c_controller_t *ctrl) {
    (void)ctrl;
    return I2C_FUNC_TENBIT | I2C_FUNC_NOSTART | I2C_FUNC_STOP;
}

static int virtual_recover(i2c_controller_t *ctrl) {
    i2c_virtual_controller_t *vc = (i2c_virtual_controller_t *)ctrl->dev_data;
    if (!vc) return I2C_ERR_INVALID_ARG;
    if (!vc->recovery_ok) {
        vc->bus_stuck = 1;
        return I2C_ERR_BUS_STUCK;
    }
    vc->bus_stuck = 0;
    vc->timeout_inject = 0;
    vc->arbitration_inject = 0;
    return 0;
}

static i2c_controller_ops_t g_virtual_ops = {
    .master_xfer = virtual_master_xfer,
    .functionality = virtual_functionality,
    .recover_bus = virtual_recover,
};

void i2c_virtual_controller_init(i2c_virtual_controller_t *vc, int bus_id, const char *name) {
    int i;
    if (!vc) return;
    vc->base.bus_id = bus_id;
    if (name) {
        int j = 0;
        while (name[j] && j < 31) { vc->base.name[j] = name[j]; j++; }
        vc->base.name[j] = '\0';
    } else {
        vc->base.name[0] = '\0';
    }
    vc->base.ops = &g_virtual_ops;
    vc->base.dev_data = vc;
    vc->num_devices = 0;
    vc->timeout_inject = 0;
    vc->arbitration_inject = 0;
    vc->partial_inject = 0;
    vc->bus_stuck = 0;
    vc->recovery_ok = 1;
    for (i = 0; i < 8; i++) {
        vc->devices[i].addr = 0;
        vc->devices[i].reg_ptr = 0;
        vc->devices[i].present = 0;
        vc->devices[i].nack_addr = 0;
        vc->devices[i].nack_data = 0;
        vc->devices[i].partial = 0;
    }
}

int i2c_virtual_device_add(i2c_virtual_controller_t *vc, uint16_t addr) {
    int i;
    if (!vc || vc->num_devices >= 8) return -1;
    for (i = 0; i < vc->num_devices; i++) {
        if (vc->devices[i].addr == addr) return -1;
    }
    i = vc->num_devices++;
    vc->devices[i].addr = addr;
    vc->devices[i].reg_ptr = 0;
    vc->devices[i].present = 1;
    vc->devices[i].nack_addr = 0;
    vc->devices[i].nack_data = 0;
    vc->devices[i].partial = 0;
    return 0;
}

void i2c_virtual_device_remove(i2c_virtual_controller_t *vc, uint16_t addr) {
    int i;
    if (!vc) return;
    for (i = 0; i < vc->num_devices; i++) {
        if (vc->devices[i].addr == addr) {
            vc->devices[i].present = 0;
            return;
        }
    }
}

void i2c_virtual_inject_timeout(i2c_virtual_controller_t *vc, int enable) { if (vc) vc->timeout_inject = enable; }
void i2c_virtual_inject_arbitration(i2c_virtual_controller_t *vc, int enable) { if (vc) vc->arbitration_inject = enable; }
void i2c_virtual_inject_partial(i2c_virtual_controller_t *vc, int enable) { if (vc) vc->partial_inject = enable; }
void i2c_virtual_inject_nack_addr(i2c_virtual_controller_t *vc, uint16_t addr, int enable) {
    int i;
    if (!vc) return;
    for (i = 0; i < vc->num_devices; i++) {
        if (vc->devices[i].addr == addr) vc->devices[i].nack_addr = enable;
    }
}
void i2c_virtual_inject_nack_data(i2c_virtual_controller_t *vc, uint16_t addr, int enable) {
    int i;
    if (!vc) return;
    for (i = 0; i < vc->num_devices; i++) {
        if (vc->devices[i].addr == addr) vc->devices[i].nack_data = enable;
    }
}
void i2c_virtual_set_recovery(i2c_virtual_controller_t *vc, int ok) { if (vc) vc->recovery_ok = ok; }