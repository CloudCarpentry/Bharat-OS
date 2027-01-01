#include "hal/hal_timer.h"
#include "hal/hal.h"
#include "bharat/cpu_limits.h"
#include "sched/sched.h"

#include <stdint.h>

static uint64_t g_ticks;

void hal_timer_tick(void) {
    if (hal_cpu_get_id() == 0U) { /* one CPU owns the global tick count */
        g_ticks++;
    }
    sched_on_timer_tick();
}

/* Ports without a timer */
__attribute__((weak)) void hal_timer_set_deadline(uint64_t when) {
    (void)when;
}

__attribute__((weak)) int hal_timer_event_start(void) {
    return -1;
}

static uint32_t g_tick_steps;         /* of the counter for each tick, the same on every CPU */
static uint64_t g_next_tick[MAX_CPUS]; /* each CPU uses its own only */

void hal_timer_set_next_tick(uint64_t when) {
    g_next_tick[hal_cpu_get_id()] = when;
    hal_timer_set_deadline(when);
}

#if SCHED_HAS_BUDGETS
void hal_timer_set_event(uint64_t when) {
    if (when < g_next_tick[hal_cpu_get_id()]) {
        hal_timer_set_deadline(when);
    }
}
#endif

int hal_timer_tick_start(uint32_t tick_hz) {
    const uint32_t steps = tick_hz != 0U ? (uint32_t)(hal_timer_read_freq() / tick_hz) : 0U;
    if (steps == 0U) {
        return -1;
    }
    g_tick_steps = steps;
    const int status = hal_timer_event_start();
    if (status == 0) {
        hal_timer_set_next_tick(hal_timer_read_counter() + steps);
    }
    return status;
}

/* Ticks stay on schedule, however late one is served. Those that passed meanwhile do not interrupt
 * any more, the scheduler counts them. */
void hal_timer_isr(void) {
    const uint32_t steps = g_tick_steps;
    const uint64_t due = g_next_tick[hal_cpu_get_id()];
    const uint64_t now = hal_timer_read_counter();
    if (steps == 0U || now < due) { /* an event, a countdown was too short, or nobody asked */
        hal_timer_set_deadline(steps == 0U ? UINT64_MAX : due);
#if SCHED_HAS_BUDGETS
        if (steps != 0U) {
            sched_on_timer_event();
        }
#endif
        return;
    }
    uint64_t next = due + steps;
    if (next <= now) {
        next = now + steps - (now - due) % steps;
    }
    hal_timer_set_next_tick(next);
    hal_timer_tick();
}

// Architecture-provided hook for capabilities truth
extern void hal_timer_arch_get_caps(hal_timer_caps_t *caps) __attribute__((weak));

static hal_timer_caps_t g_timer_caps;
static bool g_timer_caps_init = false;

const hal_timer_caps_t* hal_timer_get_capabilities(void) {
    if (!g_timer_caps_init) {
        g_timer_caps.has_counter = false;
        g_timer_caps.has_monotonic_ns = false;
        g_timer_caps.has_precise_oneshot = false;
        g_timer_caps.has_native_absolute_deadline = false;
        g_timer_caps.rate = HAL_TIMER_RATE_GUESSED;
        g_timer_caps.is_per_cpu = hal_timer_is_per_cpu();

        if (hal_timer_arch_get_caps) {
            hal_timer_arch_get_caps(&g_timer_caps);
        } else {
            // Degraded default if backend does not explicitly claim otherwise.
            uint64_t freq = hal_timer_read_freq();
            if (freq > 0) {
                g_timer_caps.has_counter = true;
            }
        }
        g_timer_caps_init = true;
    }
    return &g_timer_caps;
}

bool hal_timer_ns_to_ticks_ceil(uint64_t ns, uint64_t hz, uint64_t *out_ticks) {
    if (hz == 0 || out_ticks == NULL) {
        return false;
    }
    if (ns == 0) {
        *out_ticks = 0;
        return true;
    }

    uint64_t sec = ns / 1000000000ULL;
    uint64_t frac_ns = ns % 1000000000ULL;
    /* Whole and rest each fit for every rate below 18 GHz */
    uint64_t rest = (frac_ns * hz + 999999999ULL) / 1000000000ULL;
    uint64_t whole;
    if (__builtin_mul_overflow(sec, hz, &whole) || __builtin_add_overflow(whole, rest, out_ticks)) {
        *out_ticks = UINT64_MAX;
    }
    return true;
}

bool hal_timer_monotonic_ns(uint64_t *out_ns) {
    if (!out_ns) return false;

    const hal_timer_caps_t *caps = hal_timer_get_capabilities();
    if (!caps->has_monotonic_ns) {
        return false;
    }

    uint64_t freq = hal_timer_read_freq();
    if (freq == 0) {
        return false;
    }

    uint64_t counter = hal_timer_read_counter();

    uint64_t sec = counter / freq;
    uint64_t rem = counter % freq;
    *out_ns = (sec * 1000000000ULL) + ((rem * 1000000000ULL) / freq);

    return true;
}

/* Milliseconds from the clock, because an idle CPU 0 does not count ticks. Only without
 * such a clock does this fall back to them. Every message between CPUs asks, so the
 * division is replaced: the result may be off by less than one in a thousand, equally on
 * all CPUs. */
uint64_t hal_timer_monotonic_ticks(void) {
    static uint32_t ms_per_step; /* times 2^32; every CPU computes the same value */
    uint32_t factor = __atomic_load_n(&ms_per_step, __ATOMIC_RELAXED);
    if (factor == 0U) {
        uint64_t freq = hal_timer_get_capabilities()->has_monotonic_ns ? hal_timer_read_freq() : 0U;
        if (freq <= 1000U) {
            return g_ticks;
        }
        factor = (uint32_t)(((1000ULL << 32) + freq - 1U) / freq);
        __atomic_store_n(&ms_per_step, factor, __ATOMIC_RELAXED);
    }
    uint64_t counter = hal_timer_read_counter();
    return (counter >> 32) * factor + (((counter & UINT32_MAX) * factor) >> 32);
}

uint64_t hal_timer_read_ns(void) {
    uint64_t ns = 0;
    hal_timer_monotonic_ns(&ns);
    return ns;
}
