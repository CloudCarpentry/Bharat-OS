#include "hal/hal_timer.h"
#include "hal/hal_discovery.h"
#include "../../arch/riscv/boot/sbi.h"
#include "../include/riscv_sstc.h"
#include "hal/hal.h"

static uint64_t g_timer_timebase_freq = 10000000ULL; /* a guess, until the device tree says it */
static hal_timer_rate_t g_timer_rate = HAL_TIMER_RATE_GUESSED;
static bool g_has_sstc;

void hal_timer_set_deadline(uint64_t when) {
    if (g_has_sstc) {
        riscv_write_stimecmp(when);
    } else {
        sbi_set_timer(when);
    }
}

void hal_timer_init(void) {
    system_discovery_t* discovery = hal_get_system_discovery();
    if (discovery && discovery->timers[0].frequency > 0) {
        g_timer_timebase_freq = discovery->timers[0].frequency;
        g_timer_rate = HAL_TIMER_RATE_STATED;
    }
    g_has_sstc = discovery && discovery->riscv_sstc == RISCV_SSTC_ALL;
}

void hal_timer_init_cpu_local(uint32_t cpu_id) {
    (void)cpu_id;
    hal_timer_set_deadline(UINT64_MAX); /* silent until a tick or a deadline is set */
    // Enable Supervisor Timer Interrupt (STIE) in sie CSR
    // M-mode would use mie
#ifdef CONFIG_RISCV_M_MODE
    __asm__ volatile("csrs mie, %0" : : "r"(32)); // MTIE is bit 5
#else
    __asm__ volatile("csrs sie, %0" : : "r"(32)); // STIE is bit 5
#endif
}

int hal_timer_event_start(void) {
    hal_timer_init_cpu_local(0U); /* the boot CPU comes only here */
    return 0;
}

uint64_t hal_timer_read_counter(void) {
    uint64_t current_time;
    __asm__ volatile("rdtime %0" : "=r"(current_time));
    return current_time;
}

uint64_t hal_timer_read_freq(void) {
    return g_timer_timebase_freq;
}

bool hal_timer_is_per_cpu(void) {
    return true; // RISC-V local timer is per-hart
}

void hal_timer_arch_get_caps(hal_timer_caps_t *caps) {
    caps->has_counter = true;
    caps->has_monotonic_ns = true;
    caps->has_precise_oneshot = false; // Degraded: untested precision due to missing calibration.
    caps->has_native_absolute_deadline = true;
    caps->is_per_cpu = true;
    caps->rate = g_timer_rate;
}
