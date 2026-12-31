#include <stdint.h>

/* SiFive FE310 UART0 on hifive1_rev_b / QEMU sifive_e */
#define SIFIVE_UART0_BASE 0x10013000U
#define UART_TXDATA       (*(volatile uint32_t *)(SIFIVE_UART0_BASE + 0x00U))
#define UART_TXCTRL       (*(volatile uint32_t *)(SIFIVE_UART0_BASE + 0x08U))

extern uint32_t __flash_start;
extern uint32_t __flash_end;
extern uint32_t __data_load;
extern uint32_t __data_start;
extern uint32_t __data_end;
extern uint32_t __bss_start;
extern uint32_t __bss_end;

/* Initialized mutable .data (LMA in Flash 0x2000xxxx, VMA in DTIM 0x80000000) */
static volatile uint32_t g_init_data_magic = 0xCAFEBABEU;
static volatile uint32_t g_init_data_count = 42U;

/* Zero-initialized .bss (DTIM SRAM) */
static volatile uint32_t g_bss_zero_check;
static volatile uint32_t g_bss_array[16];

/* Immutable Flash-resident .rodata */
static const char kBanner[] = "XIP_FIXTURE: FLASH_TEXT_OK\n";

static void uart_putc(char c) {
    while ((UART_TXDATA & 0x80000000U) != 0U) {
    }
    UART_TXDATA = (uint32_t)(uint8_t)c;
}

static void uart_puts(const char *s) {
    while (*s) {
        if (*s == '\n') {
            uart_putc('\r');
        }
        uart_putc(*s++);
    }
}

void fixture_main(void) {
    UART_TXCTRL = 0x00000001U; /* Enable TX */

    uintptr_t fn_addr = (uintptr_t)&fixture_main;
    uintptr_t ro_addr = (uintptr_t)kBanner;
    uintptr_t data_vma = (uintptr_t)&g_init_data_magic;
    uintptr_t bss_vma = (uintptr_t)&g_bss_zero_check;

    /* Verify Flash/XIP placement (0x20000000..0x20400000) */
    if (fn_addr >= 0x20000000U && fn_addr < 0x20400000U &&
        ro_addr >= 0x20000000U && ro_addr < 0x20400000U) {
        uart_puts(kBanner);
    } else {
        uart_puts("XIP_FIXTURE: FLASH_TEXT_FAIL\n");
        return;
    }

    /* Verify .data was copied from Flash LMA to DTIM SRAM VMA (0x80000000..0x80004000) */
    if (data_vma >= 0x80000000U && data_vma < 0x80004000U &&
        (uintptr_t)&__data_load >= 0x20000000U &&
        g_init_data_magic == 0xCAFEBABEU && g_init_data_count == 42U) {
        g_init_data_magic = 0x12345678U; /* Confirm SRAM writability */
        if (g_init_data_magic == 0x12345678U) {
            uart_puts("XIP_FIXTURE: DATA_COPY_OK\n");
        }
    } else {
        uart_puts("XIP_FIXTURE: DATA_COPY_FAIL\n");
        return;
    }

    /* Verify .bss was zero-cleared in DTIM SRAM */
    int bss_ok = (bss_vma >= 0x80000000U && bss_vma < 0x80004000U && g_bss_zero_check == 0U);
    for (uint32_t i = 0; i < 16U; ++i) {
        if (g_bss_array[i] != 0U) {
            bss_ok = 0;
        }
    }
    if (bss_ok) {
        uart_puts("XIP_FIXTURE: BSS_ZERO_OK\n");
        uart_puts("XIP_FIXTURE: PASS\n");
    } else {
        uart_puts("XIP_FIXTURE: BSS_ZERO_FAIL\n");
    }
}
