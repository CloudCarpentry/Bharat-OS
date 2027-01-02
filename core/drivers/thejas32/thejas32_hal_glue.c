#include "thejas32_uart.h"
#include "thejas32_timer.h"
#include "rt/rt_sync.h"
#include <stddef.h>
#include <stdint.h>

extern void trap_entry(void);
void hal_irq_init_boot(void);

void hal_serial_init(void) {
    thejas32_uart_init(THEJAS32_UART0_BASE, THEJAS32_SYS_CLK_HZ, 115200U);
}

void hal_serial_write(const char *s) {
    if (!s) return;
    size_t n = 0U;
    while (s[n] != '\0') n++;
    thejas32_uart_write(THEJAS32_UART0_BASE, s, n);
}

void console_write_raw(const char *s, size_t len) {
    thejas32_uart_write(THEJAS32_UART0_BASE, s, len);
}

void hal_init(void) {
    __asm__ volatile("csrw mtvec, %0" : : "r"((uintptr_t)trap_entry));
    __asm__ volatile("csrw mscratch, zero");
    hal_serial_init();
}

void hal_timer_init(void) {
    thejas32_timer_init(0U, 1000U, true); /* 1 ms tick */
}

void hal_irq_init_boot(void) {
    /* Configure THEJAS32 PLIC threshold to 0 and enable machine external/timer interrupts */
    volatile uint32_t *plic_thresh = (volatile uint32_t *)(0x20010000UL + 0x200000UL);
    *plic_thresh = 0U;
    __asm__ volatile("csrs mie, %0" : : "r"((1U << 7) | (1U << 11)));
}

void trap_handle(uintptr_t *frame) {
    (void)frame;
    uint32_t mcause = 0U;
    __asm__ volatile("csrr %0, mcause" : "=r"(mcause));
    if (mcause & (1U << 31)) {
        uint32_t irq = mcause & 0x7FFFFFFFU;
        if (irq == 7U) {
            thejas32_timer_clear_irq(0U);
            bh_rt_tick_advance(1U);
        }
        return;
    }
    /* Synchronous exception: advance mepc past 4-byte RV32IM instruction */
    uint32_t mepc = 0U;
    __asm__ volatile("csrr %0, mepc" : "=r"(mepc));
    __asm__ volatile("csrw mepc, %0" : : "r"(mepc + 4U));
}

void sched_thread_exit_trampoline(void) {
    for (;;) {
        __asm__ volatile("wfi");
    }
}

void riscv_hart_park(void) {
    for (;;) {
        __asm__ volatile("wfi");
    }
}
