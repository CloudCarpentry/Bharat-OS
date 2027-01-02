#include "i2c_core.h"
#include "i2c_registry.h"
#include <stddef.h>

static int i2c_msg_valid(i2c_msg_t *msg, i2c_controller_t *ctrl) {
    if (!msg) return -1;
    if (i2c_validate_addr(msg->addr) != 0) return -1;
    if (msg->buf == NULL && msg->len != 0) return -1;
    if (i2c_validate_msg_flags(ctrl, msg->flags) != 0) return -1;
    /* Reject a 10-bit address submitted as a 7-bit transaction. */
    if (!(msg->flags & I2C_M_TEN) && msg->addr > 0x7F) return -1;
    /* Capability check: 10-bit transfers require controller support. */
    if (msg->flags & I2C_M_TEN) {
        if (!ctrl || !ctrl->ops || !ctrl->ops->functionality) return -1;
        if (!(ctrl->ops->functionality(ctrl) & I2C_FUNC_TENBIT)) return -1;
    }
    return 0;
}

int i2c_transfer_validate(i2c_controller_t *ctrl, i2c_msg_t *msgs, int num) {
    int i;
    if (!ctrl || !ctrl->ops || !ctrl->ops->master_xfer) return -1;
    if (!i2c_controller_is_registered(ctrl)) return -1;
    if (!msgs || num <= 0) return -1;
    if (num > 256) return -1; /* bounded */
    for (i = 0; i < num; i++) {
        if (i2c_msg_valid(&msgs[i], ctrl) != 0) return -1;
        /* Reject unsupported/unknown flags already in i2c_msg_valid */
    }
    return 0;
}

int i2c_transfer(i2c_controller_t *ctrl, i2c_msg_t *msgs, int num) {
    if (i2c_transfer_validate(ctrl, msgs, num) != 0) return -1;
    /* Validate complete transaction before submitting any part to backend. */
    return ctrl->ops->master_xfer(ctrl, msgs, num);
}

int i2c_master_send(i2c_device_t *client, const char *buf, int count) {
    i2c_msg_t msg;
    if (!client || !i2c_device_is_valid(client)) return -1;
    if (!client->controller || !i2c_controller_is_registered(client->controller)) return -1;
    if (!buf && count != 0) return -1;
    if (count < 0) return -1;
    if ((size_t)count > 0xFFFFu) return -1; /* length truncation guard */

    msg.addr = client->addr;
    msg.flags = 0;
    msg.len = (uint16_t)count;
    msg.buf = (uint8_t *)buf;

    return i2c_transfer(client->controller, &msg, 1);
}

int i2c_bus_recover(i2c_controller_t *ctrl) {
    if (!ctrl || !ctrl->ops || !ctrl->ops->recover_bus) return I2C_ERR_UNSUPPORTED;
    if (!i2c_controller_is_registered(ctrl)) return I2C_ERR_UNSUPPORTED;
    return ctrl->ops->recover_bus(ctrl);
}

int i2c_master_recv(i2c_device_t *client, char *buf, int count) {
    i2c_msg_t msg;
    if (!client || !i2c_device_is_valid(client)) return -1;
    if (!client->controller || !i2c_controller_is_registered(client->controller)) return -1;
    if (!buf && count != 0) return -1;
    if (count < 0) return -1;
    if ((size_t)count > 0xFFFFu) return -1;

    msg.addr = client->addr;
    msg.flags = I2C_M_RD;
    msg.len = (uint16_t)count;
    msg.buf = (uint8_t *)buf;

    return i2c_transfer(client->controller, &msg, 1);
}
