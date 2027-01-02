#ifndef BHARAT_THEJAS32_SPI_H
#define BHARAT_THEJAS32_SPI_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define THEJAS32_SPI0_BASE 0x10000600UL
#define THEJAS32_SPI1_BASE 0x10000700UL

#define THEJAS32_SPI_CTRL   0x00U
#define THEJAS32_SPI_STATUS 0x04U
#define THEJAS32_SPI_TX     0x08U
#define THEJAS32_SPI_RX     0x0CU
#define THEJAS32_SPI_CS     0x10U

#define THEJAS32_SPI_STAT_BUSY (1U << 0)

void thejas32_spi_init(uintptr_t base, uint32_t clk_div);
void thejas32_spi_cs(uintptr_t base, uint8_t cs_mask, bool assert_cs);
uint8_t thejas32_spi_xfer_byte(uintptr_t base, uint8_t tx);
int thejas32_spi_transfer(uintptr_t base, const uint8_t *tx, uint8_t *rx, size_t len);

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_THEJAS32_SPI_H */
