#ifndef BHARAT_THEJAS32_UART_H
#define BHARAT_THEJAS32_UART_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define THEJAS32_UART0_BASE 0x10000100UL
#define THEJAS32_UART1_BASE 0x10000200UL
#define THEJAS32_UART2_BASE 0x10000300UL

/* 16550-compatible register offsets (32-bit word-aligned on THEJAS32) */
#define THEJAS32_UART_DR   0x00U /* Data / RBR / THR */
#define THEJAS32_UART_IE   0x04U /* Interrupt Enable */
#define THEJAS32_UART_IIR  0x08U /* Interrupt ID / FCR */
#define THEJAS32_UART_LCR  0x0CU /* Line Control */
#define THEJAS32_UART_LSR  0x14U /* Line Status */

#define THEJAS32_UART_LSR_DR   (1U << 0) /* Data Ready */
#define THEJAS32_UART_LSR_THRE (1U << 5) /* TX Holding Register Empty */

void thejas32_uart_init(uintptr_t base, uint32_t sys_clk_hz, uint32_t baud);
bool thejas32_uart_tx_ready(uintptr_t base);
void thejas32_uart_putc(uintptr_t base, char c);
int thejas32_uart_getc(uintptr_t base);
void thejas32_uart_write(uintptr_t base, const char *buf, size_t len);

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_THEJAS32_UART_H */
