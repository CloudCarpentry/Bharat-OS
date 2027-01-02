#ifndef BHARAT_THEJAS32_TIMER_H
#define BHARAT_THEJAS32_TIMER_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define THEJAS32_TIMER0_BASE 0x10000A00UL
#define THEJAS32_SYS_CLK_HZ 100000000UL

/* Timer register offsets per channel (stride 0x14) */
#define THEJAS32_TIMER_LOAD(ch)    (THEJAS32_TIMER0_BASE + ((ch) * 0x14U) + 0x00U)
#define THEJAS32_TIMER_VALUE(ch)   (THEJAS32_TIMER0_BASE + ((ch) * 0x14U) + 0x04U)
#define THEJAS32_TIMER_CTRL(ch)    (THEJAS32_TIMER0_BASE + ((ch) * 0x14U) + 0x08U)
#define THEJAS32_TIMER_EOI(ch)     (THEJAS32_TIMER0_BASE + ((ch) * 0x14U) + 0x0CU)
#define THEJAS32_TIMER_STAT(ch)    (THEJAS32_TIMER0_BASE + ((ch) * 0x14U) + 0x10U)

#define THEJAS32_TIMER_CTRL_ENABLE   (1U << 0)
#define THEJAS32_TIMER_CTRL_PERIODIC (1U << 1)
#define THEJAS32_TIMER_CTRL_INTR_EN  (1U << 2)

void thejas32_timer_init(uint32_t channel, uint32_t period_us, bool enable_irq);
uint32_t thejas32_timer_read(uint32_t channel);
void thejas32_timer_clear_irq(uint32_t channel);

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_THEJAS32_TIMER_H */
