#include "thejas32_timer.h"

static inline volatile uint32_t *treg(uintptr_t addr) {
    return (volatile uint32_t *)addr;
}

void thejas32_timer_init(uint32_t channel, uint32_t period_us, bool enable_irq) {
    if (channel >= 3U) return;
    uint32_t ticks = (THEJAS32_SYS_CLK_HZ / 1000000U) * period_us;
    if (ticks == 0U) ticks = 1U;
    *treg(THEJAS32_TIMER_CTRL(channel)) = 0U;
    *treg(THEJAS32_TIMER_LOAD(channel)) = ticks;
    uint32_t ctrl = THEJAS32_TIMER_CTRL_ENABLE | THEJAS32_TIMER_CTRL_PERIODIC;
    if (enable_irq) {
        ctrl |= THEJAS32_TIMER_CTRL_INTR_EN;
    }
    *treg(THEJAS32_TIMER_CTRL(channel)) = ctrl;
}

uint32_t thejas32_timer_read(uint32_t channel) {
    if (channel >= 3U) return 0U;
    return *treg(THEJAS32_TIMER_VALUE(channel));
}

void thejas32_timer_clear_irq(uint32_t channel) {
    if (channel >= 3U) return;
    (void)*treg(THEJAS32_TIMER_EOI(channel));
}
