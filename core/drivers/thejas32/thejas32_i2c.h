#ifndef BHARAT_THEJAS32_I2C_H
#define BHARAT_THEJAS32_I2C_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define THEJAS32_I2C0_BASE 0x10000800UL
#define THEJAS32_I2C1_BASE 0x10000900UL

#define THEJAS32_I2C_PRER_LO 0x00U
#define THEJAS32_I2C_PRER_HI 0x04U
#define THEJAS32_I2C_CTR     0x08U
#define THEJAS32_I2C_TXR     0x0CU
#define THEJAS32_I2C_RXR     0x0CU
#define THEJAS32_I2C_CR      0x10U
#define THEJAS32_I2C_SR      0x10U

#define THEJAS32_I2C_CR_STA  (1U << 7)
#define THEJAS32_I2C_CR_STO  (1U << 6)
#define THEJAS32_I2C_CR_RD   (1U << 5)
#define THEJAS32_I2C_CR_WR   (1U << 4)
#define THEJAS32_I2C_CR_NACK (1U << 3)
#define THEJAS32_I2C_CR_IACK (1U << 0)

#define THEJAS32_I2C_SR_RXACK (1U << 7)
#define THEJAS32_I2C_SR_TIP   (1U << 1)

void thejas32_i2c_init(uintptr_t base, uint32_t sys_clk_hz, uint32_t bus_hz);
int thejas32_i2c_write(uintptr_t base, uint8_t addr7, const uint8_t *data, size_t len);
int thejas32_i2c_read(uintptr_t base, uint8_t addr7, uint8_t *out, size_t len);

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_THEJAS32_I2C_H */
