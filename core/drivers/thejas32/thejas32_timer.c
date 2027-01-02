#include "thejas32_timer.h"

static thejas32_timer_stats_t g_timer_stats[THEJAS32_TIMER_CHANNELS];

static inline volatile uint32_t *treg(uintptr_t addr) {
    return (volatile uint32_t *)addr;
}

uint64_t thejas32_read_mcycle64(void) {
#if defined(__riscv) && (__riscv_xlen == 32)
    uint32_t hi1 = 0U, lo = 0U, hi2 = 0U;
    do {
        __asm__ volatile("csrr %0, mcycleh" : "=r"(hi1));
        __asm__ volatile("csrr %0, mcycle" : "=r"(lo));
        __asm__ volatile("csrr %0, mcycleh" : "=r"(hi2));
    } while (hi1 != hi2);
    return ((uint64_t)hi1 << 32) | (uint64_t)lo;
#elif defined(__riscv) && (__riscv_xlen == 64)
    uint64_t val = 0ULL;
    __asm__ volatile("csrr %0, mcycle" : "=r"(val));
    return val;
#else
    return 0ULL;
#endif
}

static void timer_program_ticks(uint32_t channel, uint32_t ticks, uint32_t freq_hz, bool enable_irq) {
    if (ticks == 0U) ticks = 1U;
    *treg(THEJAS32_TIMER_CTRL(channel)) = 0U;
    (void)*treg(THEJAS32_TIMER_EOI(channel));
    *treg(THEJAS32_TIMER_LOAD(channel)) = ticks;

    uint32_t ctrl = THEJAS32_TIMER_CTRL_ENABLE | THEJAS32_TIMER_CTRL_PERIODIC;
    if (enable_irq) {
        ctrl |= THEJAS32_TIMER_CTRL_INTR_EN;
    }
    *treg(THEJAS32_TIMER_CTRL(channel)) = ctrl;

    g_timer_stats[channel].tick_hz = freq_hz;
    g_timer_stats[channel].load_ticks = ticks;
    g_timer_stats[channel].irq_count = 0ULL;
    g_timer_stats[channel].last_cycle = thejas32_read_mcycle64();
    g_timer_stats[channel].last_drift_cycles = 0;
    g_timer_stats[channel].max_abs_drift_cycles = 0;
    g_timer_stats[channel].irq_enabled = enable_irq;
    g_timer_stats[channel].running = true;
}

void thejas32_timer_init(uint32_t channel, uint32_t period_us, bool enable_irq) {
    if (channel >= THEJAS32_TIMER_CHANNELS || period_us == 0U) return;
    uint64_t ticks64 = ((uint64_t)THEJAS32_SYS_CLK_HZ * (uint64_t)period_us) / 1000000ULL;
    uint32_t ticks = (ticks64 > 0xFFFFFFFFULL) ? 0xFFFFFFFFU : (uint32_t)ticks64;
    uint32_t freq_hz = (period_us <= 1000000U) ? (1000000U / period_us) : 1U;
    timer_program_ticks(channel, ticks, freq_hz, enable_irq);
}

int thejas32_timer_init_hz(uint32_t channel, uint32_t freq_hz, bool enable_irq) {
    if (channel >= THEJAS32_TIMER_CHANNELS || freq_hz == 0U || freq_hz > THEJAS32_SYS_CLK_HZ) {
        return -1;
    }
    uint32_t ticks = (uint32_t)(THEJAS32_SYS_CLK_HZ / freq_hz);
    timer_program_ticks(channel, ticks, freq_hz, enable_irq);
    return 0;
}

void thejas32_timer_start(uint32_t channel) {
    if (channel >= THEJAS32_TIMER_CHANNELS) return;
    uint32_t ctrl = *treg(THEJAS32_TIMER_CTRL(channel));
    ctrl |= THEJAS32_TIMER_CTRL_ENABLE | THEJAS32_TIMER_CTRL_PERIODIC;
    if (g_timer_stats[channel].irq_enabled) {
        ctrl |= THEJAS32_TIMER_CTRL_INTR_EN;
    }
    *treg(THEJAS32_TIMER_CTRL(channel)) = ctrl;
    g_timer_stats[channel].running = true;
}

void thejas32_timer_stop(uint32_t channel) {
    if (channel >= THEJAS32_TIMER_CHANNELS) return;
    uint32_t ctrl = *treg(THEJAS32_TIMER_CTRL(channel));
    ctrl &= ~THEJAS32_TIMER_CTRL_ENABLE;
    *treg(THEJAS32_TIMER_CTRL(channel)) = ctrl;
    g_timer_stats[channel].running = false;
}

void thejas32_timer_set_irq_enabled(uint32_t channel, bool enable_irq) {
    if (channel >= THEJAS32_TIMER_CHANNELS) return;
    uint32_t ctrl = *treg(THEJAS32_TIMER_CTRL(channel));
    if (enable_irq) {
        (void)*treg(THEJAS32_TIMER_EOI(channel));
        ctrl |= THEJAS32_TIMER_CTRL_INTR_EN;
    } else {
        ctrl &= ~THEJAS32_TIMER_CTRL_INTR_EN;
    }
    *treg(THEJAS32_TIMER_CTRL(channel)) = ctrl;
    g_timer_stats[channel].irq_enabled = enable_irq;
}

bool thejas32_timer_is_irq_enabled(uint32_t channel) {
    if (channel >= THEJAS32_TIMER_CHANNELS) return false;
    return g_timer_stats[channel].irq_enabled;
}

uint32_t thejas32_timer_read(uint32_t channel) {
    if (channel >= THEJAS32_TIMER_CHANNELS) return 0U;
    return *treg(THEJAS32_TIMER_VALUE(channel));
}

uint32_t thejas32_timer_status(uint32_t channel) {
    if (channel >= THEJAS32_TIMER_CHANNELS) return 0U;
    return *treg(THEJAS32_TIMER_STAT(channel));
}

void thejas32_timer_clear_irq(uint32_t channel) {
    if (channel >= THEJAS32_TIMER_CHANNELS) return;
    (void)*treg(THEJAS32_TIMER_EOI(channel));
}

void thejas32_timer_record_irq_sample(uint32_t channel, uint64_t cycle_now) {
    if (channel >= THEJAS32_TIMER_CHANNELS) return;
    thejas32_timer_stats_t *st = &g_timer_stats[channel];
    if (st->irq_count > 0ULL && st->last_cycle > 0ULL && cycle_now >= st->last_cycle) {
        uint64_t delta = cycle_now - st->last_cycle;
        int64_t drift = (int64_t)delta - (int64_t)st->load_ticks;
        if (drift > 2147483647LL) drift = 2147483647LL;
        if (drift < -2147483648LL) drift = -2147483648LL;
        st->last_drift_cycles = (int32_t)drift;
        int32_t abs_d = (st->last_drift_cycles < 0) ? -st->last_drift_cycles : st->last_drift_cycles;
        if (abs_d > st->max_abs_drift_cycles) {
            st->max_abs_drift_cycles = abs_d;
        }
    }
    st->last_cycle = cycle_now;
    st->irq_count++;
}

void thejas32_timer_get_stats(uint32_t channel, thejas32_timer_stats_t *out) {
    if (!out || channel >= THEJAS32_TIMER_CHANNELS) return;
    const thejas32_timer_stats_t *st = &g_timer_stats[channel];
    out->tick_hz = st->tick_hz;
    out->load_ticks = st->load_ticks;
    out->irq_count = st->irq_count;
    out->last_cycle = st->last_cycle;
    out->last_drift_cycles = st->last_drift_cycles;
    out->max_abs_drift_cycles = st->max_abs_drift_cycles;
    out->irq_enabled = st->irq_enabled;
    out->running = st->running;
}
