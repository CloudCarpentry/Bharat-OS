#ifndef BHARAT_THEJAS32_GPIO_H
#define BHARAT_THEJAS32_GPIO_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define THEJAS32_GPIO0_BASE 0x10080000UL /* Pins 0..15 */
#define THEJAS32_GPIO1_BASE 0x10180000UL /* Pins 16..31 */
#define THEJAS32_GPIO_DIR_OFFSET 0x40000UL
#define THEJAS32_GPIO_MAX_PINS 32U

/* ARIES v3.0 onboard RGB LED & status pins */
#define ARIES_V3_LED_GREEN_PIN  22U
#define ARIES_V3_LED_BLUE_PIN   23U
#define ARIES_V3_LED_RED_PIN    24U
#define ARIES_V3_BTN_USER_PIN   18U

void thejas32_gpio_set_dir(uint32_t pin, bool output);
void thejas32_gpio_write(uint32_t pin, bool high);
bool thejas32_gpio_read(uint32_t pin);
void thejas32_gpio_toggle(uint32_t pin);

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_THEJAS32_GPIO_H */
