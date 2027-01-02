#include "thejas32_pwm.h"

static inline volatile uint32_t *preg(uintptr_t addr) {
    return (volatile uint32_t *)addr;
}

int thejas32_pwm_config(uint32_t channel, uint32_t period_ticks, uint32_t duty_ticks) {
    if (channel >= THEJAS32_PWM_CHANNELS || period_ticks == 0U) {
        return -1;
    }
    if (duty_ticks > period_ticks) {
        duty_ticks = period_ticks;
    }
    *preg(THEJAS32_PWM_CTRL(channel)) = 0U;
    *preg(THEJAS32_PWM_PERIOD(channel)) = period_ticks;
    *preg(THEJAS32_PWM_DUTY(channel)) = duty_ticks;
    *preg(THEJAS32_PWM_CTRL(channel)) = 1U;
    return 0;
}

int thejas32_pwm_set_duty_pct(uint32_t channel, uint32_t percent) {
    if (channel >= THEJAS32_PWM_CHANNELS) return -1;
    if (percent > 100U) percent = 100U;
    uint32_t period = *preg(THEJAS32_PWM_PERIOD(channel));
    if (period == 0U) period = 10000U;
    uint32_t duty = (period * percent) / 100U;
    *preg(THEJAS32_PWM_DUTY(channel)) = duty;
    return 0;
}

void thejas32_pwm_disable(uint32_t channel) {
    if (channel >= THEJAS32_PWM_CHANNELS) return;
    *preg(THEJAS32_PWM_CTRL(channel)) = 0U;
}
