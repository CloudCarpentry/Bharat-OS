#include "smp.h"
#include "hal/hal_timer.h"
#include "hal/hal_boot.h"

#define LAPIC_TIMER_DIV_OFFSET 0x3E0
#define LAPIC_TIMER_INIT_CNT_OFFSET 0x380
#define LAPIC_TIMER_CURR_CNT_OFFSET 0x390
#define LAPIC_TIMER_LVT_OFFSET 0x320

/* The legacy interval timer runs at a fixed, known rate. Its channel 2 can be
 * watched without an interrupt. */
#define PIT_HZ 1193182U
#define PIT_CHANNEL2 0x42
#define PIT_COMMAND 0x43
#define PIT_GATE 0x61
#define CALIBRATION_PIT_TICKS 11932U /* 10 ms */
#define CALIBRATION_MAX_POLLS 10000000U

extern uint32_t* g_lapic_base; // from hal_irq.c

static uint64_t g_tsc_freq = 0;
static uint64_t g_apic_timer_hz = 0; /* after the divider; 0 when not measured */
static uint64_t g_count_per_step; /* of the counter, times 2^32 */
static bool g_has_invariant_tsc = false;
static hal_timer_rate_t g_tsc_rate = HAL_TIMER_RATE_GUESSED;

static inline void lapic_write(uint32_t offset, uint32_t value) {
    *(volatile uint32_t*)((uint64_t)g_lapic_base + offset) = value;
}

static inline uint32_t lapic_read(uint32_t offset) {
    return *(volatile uint32_t*)((uint64_t)g_lapic_base + offset);
}

static inline uint64_t rdtsc(void) {
    uint32_t lo, hi;
    __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
    return ((uint64_t)hi << 32) | lo;
}

static inline void x86_cpuid(uint32_t leaf, uint32_t subleaf, uint32_t *eax, uint32_t *ebx, uint32_t *ecx, uint32_t *edx) {
    __asm__ volatile("cpuid"
        : "=a"(*eax), "=b"(*ebx), "=c"(*ecx), "=d"(*edx)
        : "a"(leaf), "c"(subleaf)
    );
}

static inline void x86_outb(uint16_t port, uint8_t value) {
    __asm__ volatile("outb %0, %1" : : "a"(value), "Nd"(port));
}

static inline uint8_t x86_inb(uint16_t port) {
    uint8_t value;
    __asm__ volatile("inb %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

/* Measures the time stamp counter and the APIC timer against the interval timer. */
static bool calibrate(uint64_t *tsc_hz, uint64_t *apic_hz) {
    lapic_write(LAPIC_TIMER_DIV_OFFSET, 0x03);           /* divide by 16 */
    lapic_write(LAPIC_TIMER_LVT_OFFSET, 32 | 0x10000);   /* masked */
    x86_outb(PIT_GATE, (uint8_t)((x86_inb(PIT_GATE) & ~0x02U) | 0x01U)); /* speaker off */
    x86_outb(PIT_COMMAND, 0xB0); /* channel 2, both bytes, output rises at zero */
    x86_outb(PIT_CHANNEL2, CALIBRATION_PIT_TICKS & 0xFFU);
    x86_outb(PIT_CHANNEL2, CALIBRATION_PIT_TICKS >> 8);

    lapic_write(LAPIC_TIMER_INIT_CNT_OFFSET, UINT32_MAX);
    uint64_t tsc = rdtsc();
    uint32_t polls = 0U;
    while ((x86_inb(PIT_GATE) & 0x20U) == 0U && polls < CALIBRATION_MAX_POLLS) {
        ++polls;
    }
    tsc = rdtsc() - tsc;
    uint32_t apic = UINT32_MAX - lapic_read(LAPIC_TIMER_CURR_CNT_OFFSET);
    lapic_write(LAPIC_TIMER_INIT_CNT_OFFSET, 0U);

    if (polls == 0U || polls == CALIBRATION_MAX_POLLS) {
        return false; /* there is no such timer */
    }
    *tsc_hz = tsc * PIT_HZ / CALIBRATION_PIT_TICKS;
    *apic_hz = (uint64_t)apic * PIT_HZ / CALIBRATION_PIT_TICKS;
    return true;
}

/* The timer counts down at a rate of its own. A little more than the measured ratio, 60 of a
 * million, because an interrupt that comes too early costs a second one. */
static void set_countdown_ratio(void) {
    uint64_t ratio = g_tsc_freq != 0U ? (g_apic_timer_hz << 32) / g_tsc_freq : 0U;
    g_count_per_step = ratio + (ratio >> 14) + 1U;
}

void hal_timer_init(void) {
    uint32_t eax, ebx, ecx, edx;

    // Check for invariant TSC (CPUID 0x80000007 EDX bit 8)
    x86_cpuid(0x80000000, 0, &eax, &ebx, &ecx, &edx);
    if (eax >= 0x80000007) {
        x86_cpuid(0x80000007, 0, &eax, &ebx, &ecx, &edx);
        g_has_invariant_tsc = (edx & (1u << 8)) != 0;
    }

    // Try to get TSC frequency from CPUID 0x15
    x86_cpuid(0, 0, &eax, &ebx, &ecx, &edx);
    if (eax >= 0x15) {
        x86_cpuid(0x15, 0, &eax, &ebx, &ecx, &edx);
        if (eax != 0 && ebx != 0 && ecx != 0) {
            g_tsc_freq = ((uint64_t)ecx * ebx) / eax;
            g_tsc_rate = HAL_TIMER_RATE_STATED;
        }
    }

    uint64_t measured_tsc = 0U;
    if (!calibrate(&measured_tsc, &g_apic_timer_hz)) {
        g_apic_timer_hz = 0U; /* no rate, no tick */
    }
    if (g_tsc_freq == 0) {
        g_tsc_freq = measured_tsc != 0U ? measured_tsc : 1000000000ULL;
        g_tsc_rate = measured_tsc != 0U ? HAL_TIMER_RATE_MEASURED : HAL_TIMER_RATE_GUESSED;
    }
    set_countdown_ratio();
}

void hal_timer_set_deadline(uint64_t when) {
    const uint64_t now = rdtsc();
    uint64_t count = 1U; /* 0 would stop it */
    if (when > now) {
        const uint64_t steps = when - now;
        /* Too long for the timer ends early, and the time is set again */
        const uint64_t most = UINT32_MAX;
        count = (steps >> 32) >= 16U ? most : 1U + (uint64_t)(((unsigned __int128)steps * g_count_per_step) >> 32);
        count = count > most ? most : count;
    }
    lapic_write(LAPIC_TIMER_INIT_CNT_OFFSET, (uint32_t)count);
}

void hal_timer_init_cpu_local(uint32_t cpu_id) {
    (void)cpu_id;
    // Map LAPIC timer to vector 32, divide by 16, one interrupt for each count
    lapic_write(LAPIC_TIMER_DIV_OFFSET, 0x03);
    lapic_write(LAPIC_TIMER_LVT_OFFSET, 32);
}

int hal_timer_event_start(void) {
    if (g_apic_timer_hz == 0U) {
        return -1;
    }
    hal_timer_init_cpu_local(0U);
    return 0;
}

void x86_delay_us(uint32_t us) {
    uint64_t start = rdtsc();
    uint64_t ticks = g_tsc_freq / 1000000U * us;
    while (rdtsc() - start < ticks) {
        __asm__ volatile("pause");
    }
}

uint64_t hal_timer_read_counter(void) {
    return rdtsc();
}

uint64_t hal_timer_read_freq(void) {
    if (g_tsc_freq == 0) {
        return 1000000000ULL;
    }
    return g_tsc_freq;
}

bool hal_timer_is_per_cpu(void) {
    return true; // LAPIC timer is per CPU
}

void hal_timer_arch_get_caps(hal_timer_caps_t *caps) {
    caps->has_counter = true;
    caps->has_monotonic_ns = g_tsc_freq > 0;
    caps->may_change_rate = !g_has_invariant_tsc; /* QEMU does not set the flag either */
    caps->rate = g_tsc_rate;
    caps->has_precise_oneshot = false; // Rounded to the APIC timer rate.
    caps->has_native_absolute_deadline = false;
    caps->is_per_cpu = true;
}
