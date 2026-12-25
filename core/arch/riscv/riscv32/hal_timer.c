#include "hal/hal_timer.h"
#include "hal/hal_ipi.h"
#include "hal/hal_discovery.h"
#include "../include/riscv_priv.h"
#include "../../arch/riscv/boot/sbi.h"

static uint32_t g_timer_timebase_freq_lo = 0;
static uint32_t g_timer_interval; /* time counter steps per tick */

static void rv32_set_deadline(uint64_t deadline) {
#if defined(BHARAT_RISCV_PRIV_MODE_M)
    sbi_set_timer(deadline);
#else
    /* RV32 passes a 64-bit argument in two registers. */
    sbi_call_simple(SBI_EXT_TIME, 0, (long)(uint32_t)deadline, (long)(uint32_t)(deadline >> 32), 0);
#endif
}

// hal_timer_init: called once at boot to configure timer parameters
void hal_timer_init(void) {
    system_discovery_t* discovery = hal_get_system_discovery();
    if (discovery && discovery->timers[0].frequency > 0) {
        g_timer_timebase_freq_lo = discovery->timers[0].frequency;
    }
}

void hal_timer_init_cpu_local(uint32_t cpu_id) {
    (void)cpu_id;
    rv32_set_deadline(UINT64_MAX); /* silent until a tick or a deadline is set */
    __asm__ volatile("csrs " RV_IE ", %0" : : "r"(1U << RV_IRQ_TIMER));
}

// hal_timer_isr: called by trap dispatcher on timer interrupt
void hal_timer_isr(void) {
    rv32_set_deadline(hal_timer_read_counter() + g_timer_interval);
    hal_timer_tick();
}

int hal_timer_source_init(uint32_t tick_hz) {
    if (tick_hz == 0U) return -1;
    g_timer_interval = (uint32_t)hal_timer_read_freq() / tick_hz;
    if (g_timer_interval == 0U) return -1;
    rv32_set_deadline(hal_timer_read_counter() + g_timer_interval);
    __asm__ volatile("csrs " RV_IE ", %0" : : "r"(1U << RV_IRQ_TIMER));
    return 0;
}

#if defined(BHARAT_RISCV_PRIV_MODE_M)
int hal_timer_tick_start(uint32_t tick_hz) {
    return hal_timer_source_init(tick_hz);
}
#endif

void hal_timer_program_periodic(uint64_t ns) {
    uint64_t ticks = (hal_timer_read_freq() * ns) / 1000000000ULL;
    rv32_set_deadline(hal_timer_read_counter() + ticks);
}

void hal_timer_program_oneshot(uint64_t ns) {
    uint64_t ticks;
    if (hal_timer_ns_to_ticks_ceil(ns, (uint64_t)g_timer_timebase_freq_lo, &ticks)) {
        rv32_set_deadline(hal_timer_read_counter() + ticks);
    }
}

uint64_t hal_timer_read_counter(void) {
    uint32_t lo, hi, again;
    // Read time as two 32-bit halves, again if the low half wrapped in between
    do {
        __asm__ volatile("rdtimeh %0" : "=r"(hi));
        __asm__ volatile("rdtime  %0" : "=r"(lo));
        __asm__ volatile("rdtimeh %0" : "=r"(again));
    } while (hi != again);
    return ((uint64_t)hi << 32) | lo;
}

uint64_t hal_timer_read_freq(void) {
    if (g_timer_timebase_freq_lo == 0) {
        return 10000000ULL; /* 10 MHz standard fallback */
    }
    return (uint64_t)g_timer_timebase_freq_lo;
}

uint64_t hal_timer_monotonic_ticks_arch(void) {
    return hal_timer_read_counter();
}

bool hal_timer_is_per_cpu(void) {
    return true;
}

// --- IPI (Software Interrupts via SBI) ---

void hal_ipi_init_cpu_local(uint32_t cpu_id) {
    (void)cpu_id;
    __asm__ volatile("csrs " RV_IE ", %0" : : "r"(1U << RV_IRQ_SOFT));
}

void hal_ipi_send(uint32_t target_cpu, hal_ipi_reason_t reason) {
    (void)reason;
    unsigned long hart_mask = (1UL << target_cpu);
    sbi_send_ipi(hart_mask, 0);
}

void hal_ipi_broadcast(uint64_t mask, hal_ipi_reason_t reason) {
    (void)reason;
    unsigned long hart_mask = (unsigned long)mask;
    sbi_send_ipi(hart_mask, 0);
}

void hal_timer_arch_get_caps(hal_timer_caps_t *caps) {
    caps->has_counter = true;
    caps->has_monotonic_ns = (g_timer_timebase_freq_lo > 0); // Degraded: currently uses 10MHz generic guess unless FDT parses it. Follow-up: Platform-Discovered RISC-V Timebase. // Degraded: currently uses 10MHz generic guess. Follow-up: Platform-Discovered RISC-V Timebase.
    caps->has_precise_oneshot = false; // Degraded: untested precision due to missing calibration.
    caps->has_native_absolute_deadline = false;
    caps->is_per_cpu = true;
}
