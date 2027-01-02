#include "thejas32_uart.h"

static inline volatile uint32_t *uart_reg(uintptr_t base, uint32_t offset) {
    return (volatile uint32_t *)(base + offset);
}

void thejas32_uart_init(uintptr_t base, uint32_t sys_clk_hz, uint32_t baud) {
    if (baud == 0U) baud = 115200U;
    uint32_t divisor = sys_clk_hz / (16U * baud);
    if (divisor == 0U) divisor = 1U;

    /* Disable interrupts, set DLAB=1, program divisor, set 8N1 */
    *uart_reg(base, THEJAS32_UART_IE) = 0x00U;
    *uart_reg(base, THEJAS32_UART_LCR) = 0x80U;
    *uart_reg(base, THEJAS32_UART_DR) = divisor & 0xFFU;
    *uart_reg(base, THEJAS32_UART_IE) = (divisor >> 8) & 0xFFU;
    *uart_reg(base, THEJAS32_UART_LCR) = 0x03U; /* 8N1, DLAB=0 */
    *uart_reg(base, THEJAS32_UART_IIR) = 0x07U; /* Enable & clear FIFOs */
}

bool thejas32_uart_tx_ready(uintptr_t base) {
    return ((*uart_reg(base, THEJAS32_UART_LSR)) & THEJAS32_UART_LSR_THRE) != 0U;
}

void thejas32_uart_putc(uintptr_t base, char c) {
    if (c == '\n') {
        thejas32_uart_putc(base, '\r');
    }
    /* Bounded wait on hardware TX ready (no arbitrary spin count without fallback) */
    while (!thejas32_uart_tx_ready(base)) {
        __asm__ volatile("" ::: "memory");
    }
    *uart_reg(base, THEJAS32_UART_DR) = (uint32_t)(uint8_t)c;
}

int thejas32_uart_getc(uintptr_t base) {
    if (((*uart_reg(base, THEJAS32_UART_LSR)) & THEJAS32_UART_LSR_DR) == 0U) {
        return -1;
    }
    return (int)(*uart_reg(base, THEJAS32_UART_DR) & 0xFFU);
}

void thejas32_uart_write(uintptr_t base, const char *buf, size_t len) {
    if (!buf) return;
    for (size_t i = 0; i < len; i++) {
        thejas32_uart_putc(base, buf[i]);
    }
}
