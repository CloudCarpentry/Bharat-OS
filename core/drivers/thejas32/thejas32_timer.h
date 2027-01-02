#ifndef BHARAT_THEJAS32_TIMER_H
#define BHARAT_THEJAS32_TIMER_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define THEJAS32_TIMER0_BASE 0x10000A00UL
#define THEJAS32_SYS_CLK_HZ 100000000UL
#define THEJAS32_TIMER_CHANNELS 3U

/* Timer register offsets per channel (stride 0x14) */
#define THEJAS32_TIMER_LOAD(ch)    (THEJAS32_TIMER0_BASE + ((ch) * 0x14U) + 0x00U)
#define THEJAS32_TIMER_VALUE(ch)   (THEJAS32_TIMER0_BASE + ((ch) * 0x14U) + 0x04U)
#define THEJAS32_TIMER_CTRL(ch)    (THEJAS32_TIMER0_BASE + ((ch) * 0x14U) + 0x08U)
#define THEJAS32_TIMER_EOI(ch)     (THEJAS32_TIMER0_BASE + ((ch) * 0x14U) + 0x0CU)
#define THEJAS32_TIMER_STAT(ch)    (THEJAS32_TIMER0_BASE + ((ch) * 0x14U) + 0x10U)

#define THEJAS32_TIMER_CTRL_ENABLE   (1U << 0)
#define THEJAS32_TIMER_CTRL_PERIODIC (1U << 1)
#define THEJAS32_TIMER_CTRL_INTR_EN  (1U << 2)

#define THEJAS32_TIMER_STAT_INT     (1U << 0)

typedef struct {
    uint32_t tick_hz;
    uint32_t load_ticks;
    uint64_t irq_count;
    uint64_t last_cycle;
    int32_t last_drift_cycles;
    int32_t max_abs_drift_cycles;
    bool irq_enabled;
    bool running;
} thejas32_timer_stats_t;

void thejas32_timer_init(uint32_t channel, uint32_t period_us, bool enable_irq);
int thejas32_timer_init_hz(uint32_t channel, uint32_t freq_hz, bool enable_irq);
void thejas32_timer_start(uint32_t channel);
void thejas32_timer_stop(uint32_t channel);
void thejas32_timer_set_irq_enabled(uint32_t channel, bool enable_irq);
bool thejas32_timer_is_irq_enabled(uint32_t channel);
uint32_t thejas32_timer_read(uint32_t channel);
uint32_t thejas32_timer_status(uint32_t channel);
void thejas32_timer_clear_irq(uint32_t channel);
void thejas32_timer_record_irq_sample(uint32_t channel, uint64_t cycle_now);
void thejas32_timer_get_stats(uint32_t channel, thejas32_timer_stats_t *out);

/* 64-bit RISC-V mcycle reader safe against 32-bit rollover */
uint64_t thejas32_read_mcycle64(void);

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_THEJAS32_TIMER_H */
