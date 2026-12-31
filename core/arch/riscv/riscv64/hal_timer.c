#include "hal/hal_timer.h"
#include "hal/hal_discovery.h"
#include "../../arch/riscv/boot/sbi.h"
#include "bharat/cpu_limits.h"
#include "hal/hal.h"

static uint64_t g_timer_timebase_freq = 0;
static uint32_t g_timer_interval;           /* time counter steps per tick */
static uint64_t g_deadline[MAX_CPUS];       /* the comparator cannot be read back */

static void timer_set_deadline(uint64_t deadline) {
    g_deadline[hal_cpu_get_id()] = deadline;
    sbi_set_timer(deadline);
}

void hal_timer_init(void) {
    system_discovery_t* discovery = hal_get_system_discovery();
    if (discovery && discovery->timers[0].frequency > 0) {
        g_timer_timebase_freq = discovery->timers[0].frequency;
    }
}

void hal_timer_init_cpu_local(uint32_t cpu_id) {
    (void)cpu_id;
    sbi_set_timer(UINT64_MAX); /* silent until a tick or a deadline is set */
    // Enable Supervisor Timer Interrupt (STIE) in sie CSR
    // M-mode would use mie
#ifdef CONFIG_RISCV_M_MODE
    __asm__ volatile("csrs mie, %0" : : "r"(32)); // MTIE is bit 5
#else
    __asm__ volatile("csrs sie, %0" : : "r"(32)); // STIE is bit 5
#endif
}

void hal_timer_program_periodic(uint64_t ns) {
    uint64_t current_time;
    __asm__ volatile("rdtime %0" : "=r"(current_time));
    uint64_t ticks = (g_timer_timebase_freq * ns) / 1000000000ULL;
    timer_set_deadline(current_time + ticks);
}

void hal_timer_program_oneshot(uint64_t ns) {
    uint64_t current_time;
    __asm__ volatile("rdtime %0" : "=r"(current_time));
    uint64_t ticks;
    if (hal_timer_ns_to_ticks_ceil(ns, g_timer_timebase_freq, &ticks)) {
        timer_set_deadline(current_time + ticks);
    }
}

int hal_timer_source_init(uint32_t tick_hz) {
    if (tick_hz == 0U) {
        return -1;
    }
    uint32_t interval = (uint32_t)(hal_timer_read_freq() / tick_hz);
    if (interval == 0U) {
        return -1;
    }
    g_timer_interval = interval; // every CPU stores the same value
    timer_set_deadline(hal_timer_read_counter() + interval);

    // Enable Supervisor Timer Interrupt (STIE) in sie CSR
#ifdef CONFIG_RISCV_M_MODE
    __asm__ volatile("csrs mie, %0" : : "r"(32)); // MTIE is bit 5
#else
    __asm__ volatile("csrs sie, %0" : : "r"(32)); // STIE is bit 5
#endif
    return 0;
}

int hal_timer_tick_start(uint32_t tick_hz) {
    return hal_timer_source_init(tick_hz);
}

void hal_timer_isr(void) {
    uint64_t now = hal_timer_read_counter();
    uint32_t late = (uint32_t)(now - g_deadline[hal_cpu_get_id()]);
    timer_set_deadline(now + hal_timer_next_tick(g_timer_interval, late));
    hal_timer_tick();
}

uint64_t hal_timer_read_counter(void) {
    uint64_t current_time;
    __asm__ volatile("rdtime %0" : "=r"(current_time));
    return current_time;
}

uint64_t hal_timer_read_freq(void) {
    if (g_timer_timebase_freq == 0) {
        return 10000000ULL; /* 10 MHz standard fallback */
    }
    return g_timer_timebase_freq;
}

uint64_t hal_timer_monotonic_ticks_arch(void) {
    return hal_timer_read_counter();
}

bool hal_timer_is_per_cpu(void) {
    return true; // RISC-V local timer is per-hart
}

void hal_timer_arch_get_caps(hal_timer_caps_t *caps) {
    caps->has_counter = true;
    caps->has_monotonic_ns = (g_timer_timebase_freq > 0); // Degraded: currently uses 10MHz generic guess unless FDT parses it. Follow-up: Platform-Discovered RISC-V Timebase. // Degraded: currently uses 10MHz generic guess. Follow-up: Platform-Discovered RISC-V Timebase.
    caps->has_precise_oneshot = false; // Degraded: untested precision due to missing calibration.
    caps->has_native_absolute_deadline = false;
    caps->is_per_cpu = true;
}
