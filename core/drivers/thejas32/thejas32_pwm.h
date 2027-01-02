#ifndef BHARAT_THEJAS32_PWM_H
#define BHARAT_THEJAS32_PWM_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define THEJAS32_PWM_BASE     0x10400000UL
#define THEJAS32_PWM_CHANNELS 8U

#define THEJAS32_PWM_CTRL(ch)   (THEJAS32_PWM_BASE + ((ch) * 0x10U) + 0x00U)
#define THEJAS32_PWM_PERIOD(ch) (THEJAS32_PWM_BASE + ((ch) * 0x10U) + 0x04U)
#define THEJAS32_PWM_DUTY(ch)   (THEJAS32_PWM_BASE + ((ch) * 0x10U) + 0x08U)

int thejas32_pwm_config(uint32_t channel, uint32_t period_ticks, uint32_t duty_ticks);
int thejas32_pwm_set_duty_pct(uint32_t channel, uint32_t percent);
void thejas32_pwm_disable(uint32_t channel);

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_THEJAS32_PWM_H */
