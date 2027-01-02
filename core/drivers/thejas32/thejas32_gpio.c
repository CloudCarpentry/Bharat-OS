#include "thejas32_gpio.h"

static uintptr_t gpio_bank_base(uint32_t pin, uint32_t *local_pin) {
    if (pin < 16U) {
        *local_pin = pin;
        return THEJAS32_GPIO0_BASE;
    }
    *local_pin = pin - 16U;
    return THEJAS32_GPIO1_BASE;
}

void thejas32_gpio_set_dir(uint32_t pin, bool output) {
    if (pin >= THEJAS32_GPIO_MAX_PINS) return;
    uint32_t lp = 0U;
    uintptr_t base = gpio_bank_base(pin, &lp);
    volatile uint32_t *dir = (volatile uint32_t *)(base + THEJAS32_GPIO_DIR_OFFSET);
    uint32_t val = *dir;
    if (output) {
        val |= (1U << lp);
    } else {
        val &= ~(1U << lp);
    }
    *dir = val;
}

void thejas32_gpio_write(uint32_t pin, bool high) {
    if (pin >= THEJAS32_GPIO_MAX_PINS) return;
    uint32_t lp = 0U;
    uintptr_t base = gpio_bank_base(pin, &lp);
    /* Address-masked data window: bits [17:2] select the pin(s) */
    volatile uint32_t *masked = (volatile uint32_t *)(base + ((1UL << lp) << 2));
    *masked = high ? (1U << lp) : 0U;
}

bool thejas32_gpio_read(uint32_t pin) {
    if (pin >= THEJAS32_GPIO_MAX_PINS) return false;
    uint32_t lp = 0U;
    uintptr_t base = gpio_bank_base(pin, &lp);
    volatile uint32_t *masked = (volatile uint32_t *)(base + ((1UL << lp) << 2));
    return (*masked & (1U << lp)) != 0U;
}

void thejas32_gpio_toggle(uint32_t pin) {
    thejas32_gpio_write(pin, !thejas32_gpio_read(pin));
}
