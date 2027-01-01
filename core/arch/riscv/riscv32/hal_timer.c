#include "hal/hal_timer.h"
#include "hal/hal_discovery.h"
#include "../include/riscv_priv.h"
#include "../../arch/riscv/boot/sbi.h"
#include "../include/riscv_sstc.h"
#include "hal/hal.h"

static uint32_t g_timer_timebase_freq_lo = 10000000U; /* a guess, until the device tree says it */
static hal_timer_rate_t g_timer_rate = HAL_TIMER_RATE_GUESSED;
#if !defined(BHARAT_RISCV_PRIV_MODE_M)
static bool g_has_sstc;
#endif

void hal_timer_set_deadline(uint64_t deadline) {
#if defined(BHARAT_RISCV_PRIV_MODE_M)
    sbi_set_timer(deadline);
#else
    if (g_has_sstc) {
        riscv_write_stimecmp(deadline);
        return;
    }
    /* RV32 passes a 64-bit argument in two registers. */
    sbi_call_simple(SBI_EXT_TIME, 0, (long)(uint32_t)deadline, (long)(uint32_t)(deadline >> 32), 0);
#endif
}

// hal_timer_init: called once at boot to configure timer parameters
void hal_timer_init(void) {
    system_discovery_t* discovery = hal_get_system_discovery();
    if (discovery && discovery->timers[0].frequency > 0) {
        g_timer_timebase_freq_lo = discovery->timers[0].frequency;
        g_timer_rate = HAL_TIMER_RATE_STATED;
    }
#if !defined(BHARAT_RISCV_PRIV_MODE_M)
    g_has_sstc = discovery && discovery->riscv_sstc == RISCV_SSTC_ALL;
#endif
}

void hal_timer_init_cpu_local(uint32_t cpu_id) {
    (void)cpu_id;
    hal_timer_set_deadline(UINT64_MAX); /* silent until a tick or a deadline is set */
    __asm__ volatile("csrs " RV_IE ", %0" : : "r"(1U << RV_IRQ_TIMER));
}

int hal_timer_event_start(void) {
    hal_timer_init_cpu_local(0U); /* the boot CPU comes only here */
    return 0;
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
    return (uint64_t)g_timer_timebase_freq_lo;
}

bool hal_timer_is_per_cpu(void) {
    return true;
}

void hal_timer_arch_get_caps(hal_timer_caps_t *caps) {
    caps->has_counter = true;
    caps->has_monotonic_ns = true;
    caps->has_precise_oneshot = false; // Degraded: untested precision due to missing calibration.
    caps->has_native_absolute_deadline = true;
    caps->is_per_cpu = true;
    caps->rate = g_timer_rate;
}
