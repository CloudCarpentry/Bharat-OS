#include "thejas32_spi.h"
#include <stdbool.h>

static inline volatile uint32_t *sreg(uintptr_t base, uint32_t off) {
    return (volatile uint32_t *)(base + off);
}

void thejas32_spi_init(uintptr_t base, uint32_t clk_div) {
    *sreg(base, THEJAS32_SPI_CTRL) = (clk_div & 0xFFU) | (1U << 8);
    *sreg(base, THEJAS32_SPI_CS) = 0xFFU; /* deassert all CS */
}

void thejas32_spi_cs(uintptr_t base, uint8_t cs_mask, bool assert_cs) {
    uint32_t cur = *sreg(base, THEJAS32_SPI_CS);
    if (assert_cs) {
        cur &= ~(uint32_t)cs_mask;
    } else {
        cur |= (uint32_t)cs_mask;
    }
    *sreg(base, THEJAS32_SPI_CS) = cur;
}

uint8_t thejas32_spi_xfer_byte(uintptr_t base, uint8_t tx) {
    *sreg(base, THEJAS32_SPI_TX) = tx;
    while ((*sreg(base, THEJAS32_SPI_STATUS) & THEJAS32_SPI_STAT_BUSY) != 0U) {
        __asm__ volatile("" ::: "memory");
    }
    return (uint8_t)(*sreg(base, THEJAS32_SPI_RX) & 0xFFU);
}

int thejas32_spi_transfer(uintptr_t base, const uint8_t *tx, uint8_t *rx, size_t len) {
    if (len == 0U) return 0;
    for (size_t i = 0; i < len; i++) {
        uint8_t out = tx ? tx[i] : 0xFFU;
        uint8_t in = thejas32_spi_xfer_byte(base, out);
        if (rx) rx[i] = in;
    }
    return 0;
}
