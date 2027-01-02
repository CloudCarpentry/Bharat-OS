/* Feature-disabled build check: GPIO core alone must link without event,
 * debounce, pinctrl or virtual sources. */
#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>

#include "../../../core/drivers/bus/gpio/gpio_core.h"

typedef struct {
    uint32_t levels;
    uint32_t dir;
} stub_ctx_t;

static int stub_dir(void *ctx, uint32_t pin, bh_gpio_dir_t dir) {
    stub_ctx_t *s = (stub_ctx_t *)ctx;
    if (dir == BH_GPIO_DIR_OUTPUT) s->dir |= (1u << pin);
    else s->dir &= ~(1u << pin);
    return 0;
}

static int stub_read(void *ctx, uint32_t pin, uint32_t *out) {
    stub_ctx_t *s = (stub_ctx_t *)ctx;
    *out = (s->levels >> pin) & 1u;
    return 0;
}

static int stub_write(void *ctx, uint32_t pin, uint32_t level) {
    stub_ctx_t *s = (stub_ctx_t *)ctx;
    if (level) s->levels |= (1u << pin);
    else s->levels &= ~(1u << pin);
    return 0;
}

int main(void) {
    stub_ctx_t ctx = {0u, 0u};
    bh_gpio_controller_ops_t ops = {
        .set_direction = stub_dir,
        .read_raw = stub_read,
        .write_raw = stub_write,
        .apply_electrical = NULL,
        .restore_safe = NULL,
        .set_irq = NULL,
        .set_debounce = NULL
    };
    bh_gpio_controller_desc_t desc = {
        .name = "stub",
        .ctx = &ctx,
        .ops = &ops,
        .num_pins = 2u,
        .capabilities = BH_GPIO_CAP_INPUT | BH_GPIO_CAP_OUTPUT
    };
    bh_gpio_controller_id_t id = 0u;
    bh_gpio_handle_t h;
    bool level = false;
    (void)bh_gpio_core_reset();
    if (bh_gpio_controller_register(&desc, &id) != 0) return 1;
    if (bh_gpio_pin_acquire(id, 0u, 1u, NULL, &h) != 0) return 1;
    ctx.levels |= 1u;
    if (bh_gpio_pin_read(&h, &level) != 0 || !level) return 1;
    if (bh_gpio_pin_init_output(&h, true) != 0) return 1;
    if (bh_gpio_pin_write(&h, false) != 0) return 1;
    if (bh_gpio_pin_release(&h) != 0) return 1;
    if (bh_gpio_controller_unregister(id) != 0) return 1;
    printf("GPIO core-only build PASSED\n");
    return 0;
}
