#include "hal/hal_timer.h"
#include "hal/hal_boot.h"
#include "hal/hal_discovery.h"
#include "hal/hal.h"
#include "hal/hal_irq.h"

#define GUESSED_HZ 62500000ULL

static uint64_t g_counter_hz;
static hal_timer_rate_t g_counter_rate = HAL_TIMER_RATE_GUESSED;

/* Only the highest exception level can set it. Firmware that forgot to leaves 0 here. */
static inline uint64_t read_cntfrq(void) {
    uint64_t frq;
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r" (frq));
    return frq;
}

static inline uint64_t read_cntpct(void) {
    uint64_t val;
    __asm__ volatile("mrs %0, cntpct_el0" : "=r" (val));
    return val;
}

static inline void write_cntp_ctl(uint32_t val) {
    __asm__ volatile("msr cntp_ctl_el0, %x0" : : "r" ((uint64_t)val));
}

void hal_timer_init(void) {
    // Generic timer is always on
    const system_discovery_t *discovery = hal_get_system_discovery();
    uint64_t frq = read_cntfrq();
    if (frq == 0 && discovery) {
        frq = discovery->timers[0].frequency;
    }
    g_counter_rate = frq != 0 ? HAL_TIMER_RATE_STATED : HAL_TIMER_RATE_GUESSED;
    g_counter_hz = frq != 0 ? frq : GUESSED_HZ;
}

void hal_timer_init_cpu_local(uint32_t cpu_id) {
    (void)cpu_id;
    hal_timer_set_deadline(UINT64_MAX); /* silent until a time is set */
    // Enable timer, unmask interrupt
    write_cntp_ctl(1);
}

void hal_timer_set_deadline(uint64_t when) {
    __asm__ volatile("msr cntp_cval_el0, %0\n\tisb" : : "r" (when));
}

int hal_timer_event_start(void) {
    write_cntp_ctl(1);
    __asm__ volatile("isb");
    return hal_interrupt_route((uint32_t)hal_irq_timer_vector(), 0);
}

uint64_t hal_timer_read_counter(void) {
    return read_cntpct();
}

uint64_t hal_timer_read_freq(void) {
    return g_counter_hz != 0 ? g_counter_hz : read_cntfrq(); /* before hal_timer_init() */
}

bool hal_timer_is_per_cpu(void) {
    return true; // ARM Generic Timer is per-core
}

void hal_timer_arch_get_caps(hal_timer_caps_t *caps) {
    uint64_t frq = hal_timer_read_freq();
    caps->has_counter = (frq > 0);
    caps->has_monotonic_ns = (frq > 0); // Read natively from architectural counter / CNTFRQ_EL0
    caps->has_precise_oneshot = (frq > 0);
    caps->has_native_absolute_deadline = true;
    caps->is_per_cpu = true;
    caps->rate = g_counter_rate;
}
