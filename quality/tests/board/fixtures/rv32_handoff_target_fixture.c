#include <stdint.h>

#define VIRT_UART0_BASE 0x10000000u
#define UART_THR        0x00u
#define UART_LSR        0x05u
#define UART_LSR_THRE   0x20u

static void uart_putc(char c) {
    volatile uint8_t *uart = (volatile uint8_t *)VIRT_UART0_BASE;
    while ((uart[UART_LSR] & UART_LSR_THRE) == 0u) {
    }
    uart[UART_THR] = (uint8_t)c;
}

static void uart_puts(const char *s) {
    while (*s != '\0') {
        if (*s == '\n') {
            uart_putc('\r');
        }
        uart_putc(*s++);
    }
}

void handoff_target_main(uint32_t hart_id, uint32_t fdt_ptr) {
    uart_puts("HANDOFF_FIXTURE: ENTRY_RELOCATED_OK\n");

    if (hart_id != 0u) {
        uart_puts("HANDOFF_FIXTURE: HART_ID_FAIL\n");
        for (;;) {
            __asm__ volatile("wfi");
        }
    }
    uart_puts("HANDOFF_FIXTURE: HART_ID_OK\n");

    if (fdt_ptr != 0x80000000u) {
        uart_puts("HANDOFF_FIXTURE: FDT_PTR_FAIL\n");
        for (;;) {
            __asm__ volatile("wfi");
        }
    }
    uart_puts("HANDOFF_FIXTURE: FDT_PTR_OK\n");

    volatile const uint32_t *fdt = (volatile const uint32_t *)(uintptr_t)fdt_ptr;
    if (fdt[0] != 0xedfe0dd0u || fdt[1] == 0u) {
        uart_puts("HANDOFF_FIXTURE: FDT_INVALID\n");
        for (;;) {
            __asm__ volatile("wfi");
        }
    }
    uart_puts("HANDOFF_FIXTURE: FDT_VALID_OK\n");
    uart_puts("HANDOFF_FIXTURE: PASS\n");

    for (;;) {
        __asm__ volatile("wfi");
    }
}

__attribute__((section(".text.init"), naked)) void _start(void) {
    __asm__ volatile(
        "li sp, 0x80010000\n"
        "j handoff_target_main\n"
    );
}
