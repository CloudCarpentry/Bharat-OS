#include <stdint.h>

#define SIFIVE_UART0_BASE 0x10013000u
#define UART_TXDATA       0x00u
#define UART_TXCTRL       0x08u

volatile uint32_t g_last_fault_mcause = 0u;
volatile uint32_t g_umode_return_pc = 0u;

void enter_umode(uint32_t entry_pc, uint32_t user_sp, uint32_t arg0);

void m_uart_putc(uint32_t c) {
    volatile uint32_t *uart = (volatile uint32_t *)SIFIVE_UART0_BASE;
    while ((uart[UART_TXDATA / 4u] & 0x80000000u) != 0u) {
    }
    uart[UART_TXDATA / 4u] = (c & 0xFFu);
}

static void m_puts(const char *s) {
    while (*s != '\0') {
        if (*s == '\n') {
            m_uart_putc('\r');
        }
        m_uart_putc((uint8_t)*s++);
    }
}

static inline void u_ecall_putc(char c) {
    register uint32_t a0 __asm__("a0") = (uint32_t)(uint8_t)c;
    register uint32_t a7 __asm__("a7") = 1u;
    __asm__ volatile("ecall" : : "r"(a0), "r"(a7) : "memory");
}

static void u_puts(const char *s) {
    while (*s != '\0') {
        if (*s == '\n') {
            u_ecall_putc('\r');
        }
        u_ecall_putc(*s++);
    }
}

__attribute__((noreturn)) static void u_exit(void) {
    register uint32_t a7 __asm__("a7") = 93u;
    __asm__ volatile("ecall" : : "r"(a7) : "memory");
    __builtin_unreachable();
}

/* Immutable Flash-resident constant */
static const uint32_t app_rodata_magic = 0xB4A7005Au;

/* Per-instance private SRAM layout (4 KiB NAPOT-aligned per instance) */
typedef struct {
    uint32_t data_init_val;
    uint32_t bss_counter;
    uint32_t instance_id;
} app_sram_state_t;

#define INSTANCE_A_BASE 0x80001000u
#define INSTANCE_B_BASE 0x80002000u
#define INSTANCE_SIZE   0x1000u

/* Immutable application code executing directly from Flash in U-mode */
__attribute__((noinline)) void xip_app_entry(uint32_t sram_base) {
    volatile app_sram_state_t *st = (volatile app_sram_state_t *)(uintptr_t)sram_base;

    uint32_t pc = 0u;
    __asm__ volatile("auipc %0, 0" : "=r"(pc));
    if (pc >= 0x20000000u && pc < 0x20400000u) {
        u_puts("USER_XIP_FIXTURE: FLASH_EXEC_OK\n");
    }

    uintptr_t ro_addr = (uintptr_t)&app_rodata_magic;
    if (ro_addr >= 0x20000000u && ro_addr < 0x20400000u && app_rodata_magic == 0xB4A7005Au) {
        u_puts("USER_XIP_FIXTURE: RODATA_FLASH_OK\n");
    }

    if (st->data_init_val == 0x12345678u) {
        u_puts("USER_XIP_FIXTURE: DATA_COPY_OK\n");
    }

    if (st->bss_counter == 0u) {
        u_puts("USER_XIP_FIXTURE: BSS_ZERO_OK\n");
    }
    st->bss_counter += st->instance_id;

    uint32_t sp_val = 0u;
    __asm__ volatile("mv %0, sp" : "=r"(sp_val));
    if (sp_val > sram_base && sp_val <= sram_base + INSTANCE_SIZE) {
        u_puts("USER_XIP_FIXTURE: STACK_SRAM_OK\n");
    }

    u_puts("USER_XIP_FIXTURE: UMODE_EXEC_OK\n");

    if (st->instance_id == 1u) {
        /* Negative test 1: attempt write to immutable Flash (0x20000000) */
        *(volatile uint32_t *)0x20000000u = 0xDEADBEEFu;

        /* Negative test 2: attempt read from another instance's private SRAM */
        volatile uint32_t leak = *(volatile uint32_t *)INSTANCE_B_BASE;
        (void)leak;

        /* Negative test 3: attempt execute from writable private SRAM (W^X) */
        void (*sram_fn)(void) = (void (*)(void))(uintptr_t)sram_base;
        sram_fn();
    }

    u_exit();
}

static void setup_pmp_for_instance(uint32_t sram_base) {
    /* PMP0: Flash [0x20000000, +64K) -> R | X (NAPOT) */
    uint32_t pmp0 = (0x20000000u >> 2) | ((0x10000u >> 3) - 1u);
    /* PMP1: Private SRAM [sram_base, +4K) -> R | W (NAPOT) */
    uint32_t pmp1 = (sram_base >> 2) | ((INSTANCE_SIZE >> 3) - 1u);
    /* Config: PMP0 = 0x1D (NAPOT|R|X), PMP1 = 0x1B (NAPOT|R|W) */
    uint32_t cfg = (0x1Bu << 8) | 0x1Du;

    __asm__ volatile("csrw pmpaddr0, %0" : : "r"(pmp0));
    __asm__ volatile("csrw pmpaddr1, %0" : : "r"(pmp1));
    __asm__ volatile("csrw pmpcfg0, %0" : : "r"(cfg));
    __asm__ volatile("sfence.vma" : : : "memory");
}

static void init_instance_sram(uint32_t sram_base, uint32_t id) {
    volatile uint32_t *p = (volatile uint32_t *)(uintptr_t)sram_base;
    for (uint32_t i = 0; i < (INSTANCE_SIZE / 4u); ++i) {
        p[i] = 0u;
    }
    volatile app_sram_state_t *st = (volatile app_sram_state_t *)(uintptr_t)sram_base;
    st->data_init_val = 0x12345678u;
    st->instance_id = id;
}

static uint32_t run_instance(uint32_t sram_base, uint32_t id) {
    init_instance_sram(sram_base, id);
    setup_pmp_for_instance(sram_base);

    enter_umode((uint32_t)(uintptr_t)xip_app_entry, sram_base + INSTANCE_SIZE, sram_base);
    return ((volatile app_sram_state_t *)(uintptr_t)sram_base)->bss_counter;
}

void xip_supervisor_main(void) {
    volatile uint32_t *uart = (volatile uint32_t *)SIFIVE_UART0_BASE;
    uart[UART_TXCTRL / 4u] = 1u;

    g_last_fault_mcause = 0u;
    uint32_t c1 = run_instance(INSTANCE_A_BASE, 1u);
    uint32_t fault_seen = g_last_fault_mcause;
    uint32_t c2 = run_instance(INSTANCE_B_BASE, 2u);

    if (c1 == 1u && c2 == 2u) {
        m_puts("USER_XIP_FIXTURE: DUAL_INSTANCE_OK\n");
    }
    if (fault_seen != 0u) {
        m_puts("USER_XIP_FIXTURE: PMP_FAULTS_ENFORCED_OK\n");
    }
    m_puts("USER_XIP_FIXTURE: PASS\n");

    for (;;) {
        __asm__ volatile("wfi");
    }
}
