#include "thejas32_uart.h"
#include "thejas32_timer.h"
#include "thejas32_irq.h"
#include "hal/hal_timer.h"
#include "hal/hal_irq.h"
#include "rt/rt_sync.h"
#include <stddef.h>
#include <stdint.h>

extern void trap_entry(void);
void hal_irq_init_boot(void);

typedef struct {
    thejas32_irq_handler_t fn;
    void *arg;
} irq_slot_t;

static irq_slot_t g_plic_handlers[THEJAS32_PLIC_NUM_SOURCES];
static thejas32_irq_stats_t g_irq_stats;
static uint32_t g_tick_hz = 1000U;
static volatile uint64_t g_monotonic_ticks = 0ULL;

static const hal_timer_caps_t g_thejas32_timer_caps = {
    .has_counter = true,
    .has_monotonic_ns = true,
    .has_precise_oneshot = false,
    .has_native_absolute_deadline = false,
    .is_per_cpu = true,
    .may_change_rate = false,
    .rate = HAL_TIMER_RATE_STATED
};

static inline volatile uint32_t *mmio32(uintptr_t addr) {
    return (volatile uint32_t *)addr;
}

static void glue_print_str(const char *s) {
    if (!s) return;
    size_t n = 0U;
    while (s[n] != '\0') n++;
    thejas32_uart_write(THEJAS32_UART0_BASE, s, n);
}

static void glue_print_hex32(uint32_t v) {
    static const char hex[] = "0123456789ABCDEF";
    char buf[11];
    buf[0] = '0';
    buf[1] = 'x';
    for (int i = 0; i < 8; i++) {
        buf[2 + i] = hex[(v >> ((7 - i) * 4)) & 0xFU];
    }
    buf[10] = '\0';
    thejas32_uart_write(THEJAS32_UART0_BASE, buf, 10U);
}

static void glue_print_u32(uint32_t v) {
    char buf[12];
    int idx = 11;
    buf[idx] = '\0';
    if (v == 0U) {
        thejas32_uart_write(THEJAS32_UART0_BASE, "0", 1U);
        return;
    }
    while (v > 0U && idx > 0) {
        buf[--idx] = (char)('0' + (v % 10U));
        v /= 10U;
    }
    thejas32_uart_write(THEJAS32_UART0_BASE, &buf[idx], (size_t)(11 - idx));
}

void hal_serial_init(void) {
    thejas32_uart_init(THEJAS32_UART0_BASE, THEJAS32_SYS_CLK_HZ, 115200U);
}

void hal_serial_write(const char *s) {
    glue_print_str(s);
}

void console_write_raw(const char *s, size_t len) {
    thejas32_uart_write(THEJAS32_UART0_BASE, s, len);
}

void hal_init(void) {
    __asm__ volatile("csrw mtvec, %0" : : "r"((uintptr_t)trap_entry));
    __asm__ volatile("csrw mscratch, zero");
    hal_serial_init();
}

/* ── PLIC Control ──────────────────────────────────────────────────────── */

void thejas32_plic_set_priority(uint32_t source, uint32_t prio) {
    if (source == 0U || source >= THEJAS32_PLIC_NUM_SOURCES) return;
    *mmio32(THEJAS32_PLIC_PRIORITY(source)) = prio;
}

void thejas32_plic_enable_source(uint32_t source) {
    if (source == 0U || source >= THEJAS32_PLIC_NUM_SOURCES) return;
    volatile uint32_t *reg = mmio32(THEJAS32_PLIC_ENABLE(source));
    *reg |= (1U << (source % 32U));
}

void thejas32_plic_disable_source(uint32_t source) {
    if (source == 0U || source >= THEJAS32_PLIC_NUM_SOURCES) return;
    volatile uint32_t *reg = mmio32(THEJAS32_PLIC_ENABLE(source));
    *reg &= ~(1U << (source % 32U));
}

void thejas32_plic_set_threshold(uint32_t threshold) {
    *mmio32(THEJAS32_PLIC_THRESHOLD) = threshold;
}

uint32_t thejas32_plic_claim(void) {
    return *mmio32(THEJAS32_PLIC_CLAIM_COMPLETE);
}

void thejas32_plic_complete(uint32_t source) {
    if (source != 0U) {
        *mmio32(THEJAS32_PLIC_CLAIM_COMPLETE) = source;
    }
}

int thejas32_irq_register(uint32_t source, thejas32_irq_handler_t handler, void *arg) {
    if (source == 0U || source >= THEJAS32_PLIC_NUM_SOURCES) return -1;
    uint32_t s = bh_rt_irq_save();
    g_plic_handlers[source].fn = handler;
    g_plic_handlers[source].arg = arg;
    bh_rt_irq_restore(s);
    return 0;
}

void thejas32_irq_get_stats(thejas32_irq_stats_t *out) {
    if (!out) return;
    uint32_t s = bh_rt_irq_save();
    out->timer_irqs = g_irq_stats.timer_irqs;
    out->external_irqs = g_irq_stats.external_irqs;
    out->unexpected_irqs = g_irq_stats.unexpected_irqs;
    out->spurious_plic_claims = g_irq_stats.spurious_plic_claims;
    out->last_unexpected_cause = g_irq_stats.last_unexpected_cause;
    out->last_unexpected_source = g_irq_stats.last_unexpected_source;
    bh_rt_irq_restore(s);
}

void thejas32_cpu_enable_global_irq(void) {
    __asm__ volatile("csrsi mstatus, 8" ::: "memory");
}

void thejas32_cpu_disable_global_irq(void) {
    __asm__ volatile("csrci mstatus, 8" ::: "memory");
}

void hal_irq_init_boot(void) {
    for (uint32_t i = 0; i < THEJAS32_PLIC_NUM_SOURCES; i++) {
        g_plic_handlers[i].fn = NULL;
        g_plic_handlers[i].arg = NULL;
    }
    /* Mask all PLIC sources initially */
    *mmio32(THEJAS32_PLIC_BASE + 0x2000UL) = 0U;
    *mmio32(THEJAS32_PLIC_BASE + 0x2004UL) = 0U;
    thejas32_plic_set_threshold(0U);

    /* Enable Machine External Interrupt (MEIE, bit 11) and Machine Timer Interrupt (MTIE, bit 7) */
    __asm__ volatile("csrs mie, %0" : : "r"((1U << RISCV_M_IRQ_TIMER) | (1U << RISCV_M_IRQ_EXTERNAL)));
}

int hal_irq_enable(uint32_t irq) {
    if (irq == 0U || irq >= THEJAS32_PLIC_NUM_SOURCES) return -1;
    thejas32_plic_set_priority(irq, 1U);
    thejas32_plic_enable_source(irq);
    return 0;
}

int hal_irq_disable(uint32_t irq) {
    if (irq == 0U || irq >= THEJAS32_PLIC_NUM_SOURCES) return -1;
    thejas32_plic_disable_source(irq);
    return 0;
}

void hal_irq_eoi(uint32_t irq) {
    thejas32_plic_complete(irq);
}

/* ── Hardware Timer HAL ────────────────────────────────────────────────── */

static void timer0_plic_isr(uint32_t source, void *arg) {
    (void)source;
    (void)arg;
    hal_timer_isr();
}

int hal_timer_tick_start(uint32_t tick_hz) {
    if (tick_hz == 0U || tick_hz > 100000U) return -1;
    g_tick_hz = tick_hz;
    g_monotonic_ticks = 0ULL;
    (void)thejas32_irq_register(THEJAS32_PLIC_SRC_TIMER0, timer0_plic_isr, NULL);
    thejas32_plic_set_priority(THEJAS32_PLIC_SRC_TIMER0, 2U);
    thejas32_plic_enable_source(THEJAS32_PLIC_SRC_TIMER0);
    if (thejas32_timer_init_hz(0U, tick_hz, true) != 0) {
        return -1;
    }
    return 0;
}

void hal_timer_init(void) {
    (void)hal_timer_tick_start(1000U); /* Default 1000 Hz (1 ms tick) */
}

void hal_timer_init_cpu_local(uint32_t cpu_id) {
    (void)cpu_id;
}

uint64_t hal_timer_read_counter(void) {
    return thejas32_read_mcycle64();
}

uint64_t hal_timer_read_freq(void) {
    return (uint64_t)THEJAS32_SYS_CLK_HZ;
}

uint64_t hal_timer_monotonic_ticks(void) {
    return (uint64_t)bh_rt_now_ms();
}

bool hal_timer_monotonic_ns(uint64_t *out_ns) {
    if (!out_ns) return false;
    uint64_t cyc = thejas32_read_mcycle64();
    /* 100 MHz => 10 ns per cycle */
    *out_ns = cyc * 10ULL;
    return true;
}

uint64_t hal_timer_read_ns(void) {
    uint64_t ns = 0ULL;
    (void)hal_timer_monotonic_ns(&ns);
    return ns;
}

void hal_timer_tick(void) {
    static uint32_t subtick = 0U;
    g_monotonic_ticks++;
    if (g_tick_hz == 1000U) {
        bh_rt_hw_tick_isr(1U);
    } else if (g_tick_hz > 1000U) {
        uint32_t div = g_tick_hz / 1000U;
        subtick++;
        if (subtick >= div) {
            subtick = 0U;
            bh_rt_hw_tick_isr(1U);
        }
    } else {
        bh_rt_hw_tick_isr(1000U / g_tick_hz);
    }
}

void hal_timer_isr(void) {
    uint64_t cyc = thejas32_read_mcycle64();
    thejas32_timer_clear_irq(0U);
    thejas32_timer_record_irq_sample(0U, cyc);
    g_irq_stats.timer_irqs++;
    hal_timer_tick();
}

bool hal_timer_is_per_cpu(void) {
    return true;
}

const hal_timer_caps_t *hal_timer_get_capabilities(void) {
    return &g_thejas32_timer_caps;
}

/* ── Trap & Exception Handling ─────────────────────────────────────────── */

static const char *riscv_exc_name(uint32_t cause) {
    switch (cause) {
    case 0U:  return "INSTR_MISALIGNED";
    case 1U:  return "INSTR_ACCESS_FAULT";
    case 2U:  return "ILLEGAL_INSTRUCTION";
    case 3U:  return "BREAKPOINT";
    case 4U:  return "LOAD_MISALIGNED";
    case 5U:  return "LOAD_ACCESS_FAULT";
    case 6U:  return "STORE_MISALIGNED";
    case 7U:  return "STORE_ACCESS_FAULT";
    case 8U:  return "ECALL_U";
    case 9U:  return "ECALL_S";
    case 11U: return "ECALL_M";
    default:  return "UNKNOWN_EXCEPTION";
    }
}

void trap_handle(uintptr_t *frame) {
    (void)frame;
    uint32_t mcause = 0U;
    __asm__ volatile("csrr %0, mcause" : "=r"(mcause));

    if (mcause & (1U << 31)) {
        uint32_t irq_cause = mcause & 0x7FFFFFFFU;
        if (irq_cause == RISCV_M_IRQ_EXTERNAL) {
            g_irq_stats.external_irqs++;
            uint32_t src = thejas32_plic_claim();
            if (src == 0U) {
                g_irq_stats.spurious_plic_claims++;
                return;
            }
            if (src < THEJAS32_PLIC_NUM_SOURCES && g_plic_handlers[src].fn != NULL) {
                g_plic_handlers[src].fn(src, g_plic_handlers[src].arg);
            } else {
                g_irq_stats.unexpected_irqs++;
                g_irq_stats.last_unexpected_source = src;
                glue_print_str("[IRQ] Unexpected PLIC source=");
                glue_print_u32(src);
                glue_print_str(" (masking)\n");
                thejas32_plic_disable_source(src);
            }
            thejas32_plic_complete(src);
            return;
        }

        if (irq_cause == RISCV_M_IRQ_TIMER) {
            /* Machine Timer Interrupt (MTIP) — only expected if CLINT is explicitly used */
            g_irq_stats.unexpected_irqs++;
            g_irq_stats.last_unexpected_cause = irq_cause;
            __asm__ volatile("csrc mie, %0" : : "r"(1U << RISCV_M_IRQ_TIMER));
            return;
        }

        g_irq_stats.unexpected_irqs++;
        g_irq_stats.last_unexpected_cause = irq_cause;
        glue_print_str("[IRQ] Unexpected mcause irq=");
        glue_print_u32(irq_cause);
        glue_print_str("\n");
        return;
    }

    /* Synchronous exception: NEVER advance mepc silently. Report and halt safely. */
    uint32_t mepc = 0U, mtval = 0U, mstatus = 0U;
    __asm__ volatile("csrr %0, mepc" : "=r"(mepc));
    __asm__ volatile("csrr %0, mtval" : "=r"(mtval));
    __asm__ volatile("csrr %0, mstatus" : "=r"(mstatus));

    thejas32_cpu_disable_global_irq();
    glue_print_str("[TRAP] FATAL EXCEPTION: ");
    glue_print_str(riscv_exc_name(mcause));
    glue_print_str(" cause=");
    glue_print_u32(mcause);
    glue_print_str(" mepc=");
    glue_print_hex32(mepc);
    glue_print_str(" mtval=");
    glue_print_hex32(mtval);
    glue_print_str(" mstatus=");
    glue_print_hex32(mstatus);
    glue_print_str("\n");

    for (;;) {
        __asm__ volatile("wfi");
    }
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
