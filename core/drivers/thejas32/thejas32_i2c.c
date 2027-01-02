#include "thejas32_i2c.h"
#include "rt/rt_sync.h"

static inline volatile uint32_t *ireg(uintptr_t base, uint32_t off) {
    return (volatile uint32_t *)(base + off);
}

static int i2c_wait_tip(uintptr_t base, uint32_t timeout_ms) {
    uint32_t start = bh_rt_now_ms();
    while ((*ireg(base, THEJAS32_I2C_SR) & THEJAS32_I2C_SR_TIP) != 0U) {
        if ((bh_rt_now_ms() - start) > timeout_ms) {
            return -1;
        }
    }
    return 0;
}

void thejas32_i2c_init(uintptr_t base, uint32_t sys_clk_hz, uint32_t bus_hz) {
    if (bus_hz == 0U) bus_hz = 100000U;
    uint32_t prescale = (sys_clk_hz / (5U * bus_hz)) - 1U;
    *ireg(base, THEJAS32_I2C_CTR) = 0x00U;
    *ireg(base, THEJAS32_I2C_PRER_LO) = prescale & 0xFFU;
    *ireg(base, THEJAS32_I2C_PRER_HI) = (prescale >> 8) & 0xFFU;
    *ireg(base, THEJAS32_I2C_CTR) = 0x80U; /* EN */
}

int thejas32_i2c_write(uintptr_t base, uint8_t addr7, const uint8_t *data, size_t len) {
    if (!data && len > 0U) return -1;
    *ireg(base, THEJAS32_I2C_TXR) = (uint32_t)(addr7 << 1);
    *ireg(base, THEJAS32_I2C_CR) = THEJAS32_I2C_CR_STA | THEJAS32_I2C_CR_WR;
    if (i2c_wait_tip(base, 10U) != 0) return -2;
    if ((*ireg(base, THEJAS32_I2C_SR) & THEJAS32_I2C_SR_RXACK) != 0U) {
        *ireg(base, THEJAS32_I2C_CR) = THEJAS32_I2C_CR_STO;
        return -3; /* NACK */
    }
    for (size_t i = 0; i < len; i++) {
        *ireg(base, THEJAS32_I2C_TXR) = data[i];
        uint32_t cr = THEJAS32_I2C_CR_WR;
        if (i + 1U == len) cr |= THEJAS32_I2C_CR_STO;
        *ireg(base, THEJAS32_I2C_CR) = cr;
        if (i2c_wait_tip(base, 10U) != 0) return -2;
    }
    if (len == 0U) {
        *ireg(base, THEJAS32_I2C_CR) = THEJAS32_I2C_CR_STO;
    }
    return 0;
}

int thejas32_i2c_read(uintptr_t base, uint8_t addr7, uint8_t *out, size_t len) {
    if (!out || len == 0U) return -1;
    *ireg(base, THEJAS32_I2C_TXR) = (uint32_t)((addr7 << 1) | 1U);
    *ireg(base, THEJAS32_I2C_CR) = THEJAS32_I2C_CR_STA | THEJAS32_I2C_CR_WR;
    if (i2c_wait_tip(base, 10U) != 0) return -2;
    if ((*ireg(base, THEJAS32_I2C_SR) & THEJAS32_I2C_SR_RXACK) != 0U) {
        *ireg(base, THEJAS32_I2C_CR) = THEJAS32_I2C_CR_STO;
        return -3;
    }
    for (size_t i = 0; i < len; i++) {
        uint32_t cr = THEJAS32_I2C_CR_RD;
        if (i + 1U == len) cr |= THEJAS32_I2C_CR_NACK | THEJAS32_I2C_CR_STO;
        *ireg(base, THEJAS32_I2C_CR) = cr;
        if (i2c_wait_tip(base, 10U) != 0) return -2;
        out[i] = (uint8_t)(*ireg(base, THEJAS32_I2C_RXR) & 0xFFU);
    }
    return 0;
}
