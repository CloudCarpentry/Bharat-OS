#include "thejas32_i2c_adapter.h"
#include "thejas32_i2c.h"
#include "i2c_registry.h"
#include <stddef.h>
#include <stdint.h>

static thejas32_i2c_backend_t *backend_from_ctrl(i2c_controller_t *ctrl) {
    if (!ctrl || !ctrl->dev_data) return NULL;
    return (thejas32_i2c_backend_t *)ctrl->dev_data;
}

static uint32_t hw_read(thejas32_i2c_backend_t *b, uintptr_t base, uint32_t off) {
    if (b && b->hw_ops && b->hw_ops->read_reg) {
        return b->hw_ops->read_reg(b->hw_ctx, base, off);
    }
    return *((volatile uint32_t *)(base + off));
}

static void hw_write(thejas32_i2c_backend_t *b, uintptr_t base, uint32_t off, uint32_t val) {
    if (b && b->hw_ops && b->hw_ops->write_reg) {
        b->hw_ops->write_reg(b->hw_ctx, base, off, val);
        return;
    }
    *((volatile uint32_t *)(base + off)) = val;
}

static uint32_t hw_now(thejas32_i2c_backend_t *b) {
    if (b && b->hw_ops && b->hw_ops->now_ms) {
        return b->hw_ops->now_ms(b->hw_ctx);
    }
    return 0U;
}

static int wait_tip(thejas32_i2c_backend_t *b, uintptr_t base, uint32_t timeout_ms) {
    uint32_t start = hw_now(b);
    while ((hw_read(b, base, THEJAS32_I2C_SR) & THEJAS32_I2C_SR_TIP) != 0U) {
        if ((hw_now(b) - start) > timeout_ms) {
            return -1;
        }
    }
    return 0;
}

int thejas32_i2c_master_xfer(i2c_controller_t *ctrl, i2c_msg_t *msgs, int num) {
    thejas32_i2c_backend_t *b = backend_from_ctrl(ctrl);
    if (!b || !msgs || num <= 0) return I2C_ERR_INVALID_ARG;

    uintptr_t base = b->base;
    int m;
    for (m = 0; m < num; m++) {
        i2c_msg_t *msg = &msgs[m];
        if (!msg) return I2C_ERR_INVALID_ARG;

        uint16_t addr = msg->addr;
        /* Only 7-bit addressing supported by this hardware. */
        if (msg->flags & I2C_M_TEN) return I2C_ERR_UNSUPPORTED;
        if (addr > 0x7F) return I2C_ERR_INVALID_ARG;

        if (msg->flags & I2C_M_RD) {
            /* Read transaction */
            hw_write(b, base, THEJAS32_I2C_TXR, (uint32_t)((addr << 1) | 1U));
            hw_write(b, base, THEJAS32_I2C_CR, THEJAS32_I2C_CR_STA | THEJAS32_I2C_CR_WR);
            if (wait_tip(b, base, 10U) != 0) return I2C_ERR_TIMEOUT;
            if ((hw_read(b, base, THEJAS32_I2C_SR) & THEJAS32_I2C_SR_RXACK) != 0U) {
                hw_write(b, base, THEJAS32_I2C_CR, THEJAS32_I2C_CR_STO);
                return I2C_ERR_NACK_ADDR;
            }
            for (uint16_t i = 0; i < msg->len; i++) {
                uint32_t cr = THEJAS32_I2C_CR_RD;
                if (i + 1U == msg->len) cr |= THEJAS32_I2C_CR_NACK | THEJAS32_I2C_CR_STO;
                hw_write(b, base, THEJAS32_I2C_CR, cr);
                if (wait_tip(b, base, 10U) != 0) return I2C_ERR_TIMEOUT;
                if (msg->buf) msg->buf[i] = (uint8_t)(hw_read(b, base, THEJAS32_I2C_RXR) & 0xFFU);
            }
        } else {
            /* Write transaction */
            hw_write(b, base, THEJAS32_I2C_TXR, (uint32_t)(addr << 1));
            hw_write(b, base, THEJAS32_I2C_CR, THEJAS32_I2C_CR_STA | THEJAS32_I2C_CR_WR);
            if (wait_tip(b, base, 10U) != 0) return I2C_ERR_TIMEOUT;
            if ((hw_read(b, base, THEJAS32_I2C_SR) & THEJAS32_I2C_SR_RXACK) != 0U) {
                hw_write(b, base, THEJAS32_I2C_CR, THEJAS32_I2C_CR_STO);
                return I2C_ERR_NACK_ADDR;
            }
            for (uint16_t i = 0; i < msg->len; i++) {
                if (msg->buf) hw_write(b, base, THEJAS32_I2C_TXR, msg->buf[i]);
                uint32_t cr = THEJAS32_I2C_CR_WR;
                if (i + 1U == msg->len) cr |= THEJAS32_I2C_CR_STO;
                hw_write(b, base, THEJAS32_I2C_CR, cr);
                if (wait_tip(b, base, 10U) != 0) return I2C_ERR_TIMEOUT;
            }
            if (msg->len == 0U) {
                hw_write(b, base, THEJAS32_I2C_CR, THEJAS32_I2C_CR_STO);
            }
        }
    }
    return 0;
}

uint32_t thejas32_i2c_functionality(i2c_controller_t *ctrl) {
    (void)ctrl;
    /* 7-bit addressing only; no advanced flags. */
    return I2C_FUNC_I2C;
}

int thejas32_i2c_recover_bus(i2c_controller_t *ctrl) {
    thejas32_i2c_backend_t *b = backend_from_ctrl(ctrl);
    if (!b) return I2C_ERR_INVALID_ARG;
    /* Attempt STOP to release bus. */
    hw_write(b, b->base, THEJAS32_I2C_CR, THEJAS32_I2C_CR_STO);
    return 0;
}

int thejas32_i2c_backend_init(thejas32_i2c_backend_t *backend,
                             int bus_id,
                             const char *name,
                             uintptr_t base,
                             uint32_t sys_clk_hz,
                             uint32_t bus_hz,
                             void *hw_ctx,
                             const thejas32_i2c_hw_ops_t *hw_ops) {
    if (!backend) return -1;
    if (bus_hz == 0U) bus_hz = 100000U;
    if (sys_clk_hz == 0U) sys_clk_hz = 50000000U;

    backend->base = base;
    backend->sys_clk_hz = sys_clk_hz;
    backend->bus_hz = bus_hz;
    backend->hw_ctx = hw_ctx;
    backend->hw_ops = hw_ops;

    /* Init controller struct. */
    backend->controller.bus_id = bus_id;
    if (name) {
        int j = 0;
        while (name[j] && j < 31) { backend->controller.name[j] = name[j]; j++; }
        backend->controller.name[j] = '\0';
    } else {
        backend->controller.name[0] = '\0';
    }
    static i2c_controller_ops_t thejas32_ops = {
        .master_xfer = thejas32_i2c_master_xfer,
        .functionality = thejas32_i2c_functionality,
        .recover_bus = thejas32_i2c_recover_bus,
    };
    backend->controller.ops = &thejas32_ops;
    backend->controller.dev_data = backend;
    backend->controller.removed = 0;
    backend->controller.generation = 0;

    /* Init hardware registers. */
    uint32_t prescale = (sys_clk_hz / (5U * bus_hz)) - 1U;
    hw_write(backend, base, THEJAS32_I2C_CTR, 0x00U);
    hw_write(backend, base, THEJAS32_I2C_PRER_LO, prescale & 0xFFU);
    hw_write(backend, base, THEJAS32_I2C_PRER_HI, (prescale >> 8) & 0xFFU);
    hw_write(backend, base, THEJAS32_I2C_CTR, 0x80U); /* EN */

    /* Register with generic framework. */
    if (i2c_controller_register(&backend->controller) != 0) return -1;
    return 0;
}

void thejas32_i2c_backend_deinit(thejas32_i2c_backend_t *backend) {
    if (!backend) return;
    i2c_controller_unregister(&backend->controller);
    backend->controller.removed = 1;
}