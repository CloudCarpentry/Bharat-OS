#include "gpio_virtual.h"
#include "gpio_event.h"
#include "bharat/uapi/sys_errno.h"
#include <stddef.h>

#define BH_GPIO_VIRTUAL_DEFAULT_CAPS ( \
    BH_GPIO_CAP_INPUT | BH_GPIO_CAP_OUTPUT | BH_GPIO_CAP_PULL_UP | \
    BH_GPIO_CAP_PULL_DOWN | BH_GPIO_CAP_HIZ | BH_GPIO_CAP_OPEN_DRAIN | \
    BH_GPIO_CAP_DRIVE_STRENGTH | \
    BH_GPIO_CAP_IRQ_EDGE | BH_GPIO_CAP_IRQ_LEVEL | BH_GPIO_CAP_SAFE_RESTORE)

static bool pin_valid(const bh_gpio_virtual_t *v, uint32_t pin) {
    return v != NULL && pin < v->cfg.num_pins && pin < BH_GPIO_VIRTUAL_MAX_PINS;
}

static bool pin_masked(uint32_t mask, uint32_t pin) {
    return (mask & (1u << pin)) != 0u;
}

static void set_pin_bit(uint32_t *mask, uint32_t pin, bool on) {
    if (on) {
        *mask |= (1u << pin);
    } else {
        *mask &= ~(1u << pin);
    }
}

static int v_set_direction(void *ctx, uint32_t pin, bh_gpio_dir_t dir) {
    bh_gpio_virtual_t *v = (bh_gpio_virtual_t *)ctx;
    if (!pin_valid(v, pin)) return -SYS_EINVAL;
    v->backend_calls++;
    if (v->disappeared) return -SYS_ENODEV;
    if (pin_masked(v->fail_direction_mask, pin)) return -SYS_EIO;
    set_pin_bit(&v->direction_mask, pin, dir == BH_GPIO_DIR_OUTPUT);
    return 0;
}

static int v_read_raw(void *ctx, uint32_t pin, uint32_t *level_out) {
    bh_gpio_virtual_t *v = (bh_gpio_virtual_t *)ctx;
    if (!pin_valid(v, pin) || !level_out) return -SYS_EINVAL;
    v->backend_calls++;
    if (v->disappeared) return -SYS_ENODEV;
    if (pin_masked(v->direction_mask, pin)) {
        *level_out = pin_masked(v->output_levels, pin) ? 1u : 0u;
    } else {
        *level_out = pin_masked(v->input_levels, pin) ? 1u : 0u;
    }
    return 0;
}

static int v_write_raw(void *ctx, uint32_t pin, uint32_t level) {
    bh_gpio_virtual_t *v = (bh_gpio_virtual_t *)ctx;
    if (!pin_valid(v, pin)) return -SYS_EINVAL;
    v->backend_calls++;
    if (v->disappeared) return -SYS_ENODEV;
    set_pin_bit(&v->output_levels, pin, level != 0u);
    return 0;
}

static int v_apply_electrical(void *ctx, uint32_t pin,
                              const bh_gpio_pin_config_t *cfg) {
    bh_gpio_virtual_t *v = (bh_gpio_virtual_t *)ctx;
    if (!pin_valid(v, pin) || !cfg) return -SYS_EINVAL;
    v->backend_calls++;
    if (v->disappeared) return -SYS_ENODEV;
    if (pin_masked(v->unsupported_electrical_mask, pin)) return -SYS_ENOSYS;
    if (pin_masked(v->fail_electrical_mask, pin)) return -SYS_EIO;
    if (pin_masked(v->fail_electrical_once_mask, pin)) {
        v->fail_electrical_once_mask &= ~(1u << pin);
        return -SYS_EIO;
    }
    set_pin_bit(&v->pull_up_mask, pin, cfg->pull == BH_GPIO_PULL_UP);
    set_pin_bit(&v->pull_down_mask, pin, cfg->pull == BH_GPIO_PULL_DOWN);
    set_pin_bit(&v->hiz_mask, pin, cfg->pull == BH_GPIO_PULL_HIZ);
    set_pin_bit(&v->open_drain_mask, pin, cfg->open_drain);
    set_pin_bit(&v->active_low_mask, pin, cfg->active_low);
    return 0;
}

static int v_restore_safe(void *ctx, uint32_t pin) {
    bh_gpio_virtual_t *v = (bh_gpio_virtual_t *)ctx;
    if (!pin_valid(v, pin)) return -SYS_EINVAL;
    v->backend_calls++;
    if (v->disappeared) return -SYS_ENODEV;
    if (v->rollback_fail) return -SYS_EIO;
    set_pin_bit(&v->direction_mask, pin, false);
    set_pin_bit(&v->pull_up_mask, pin, false);
    set_pin_bit(&v->pull_down_mask, pin, false);
    set_pin_bit(&v->hiz_mask, pin, false);
    set_pin_bit(&v->open_drain_mask, pin, false);
    set_pin_bit(&v->active_low_mask, pin, false);
    v->irq_triggers[pin] = 0u;
    return 0;
}

static int v_set_irq(void *ctx, uint32_t pin, uint32_t trigger_mask, bool enable) {
    bh_gpio_virtual_t *v = (bh_gpio_virtual_t *)ctx;
    if (!pin_valid(v, pin)) return -SYS_EINVAL;
    v->backend_calls++;
    if (v->disappeared) return -SYS_ENODEV;
    v->irq_triggers[pin] = enable ? trigger_mask : 0u;
    return 0;
}

static int v_set_debounce(void *ctx, uint32_t pin, uint32_t interval_ticks,
                          bool enable) {
    bh_gpio_virtual_t *v = (bh_gpio_virtual_t *)ctx;
    if (!pin_valid(v, pin)) return -SYS_EINVAL;
    v->backend_calls++;
    if (v->disappeared) return -SYS_ENODEV;
    v->hw_debounce_ticks[pin] = enable ? interval_ticks : 0u;
    return 0;
}

static const bh_gpio_controller_ops_t g_virtual_ops = {
    .set_direction = v_set_direction,
    .read_raw = v_read_raw,
    .write_raw = v_write_raw,
    .apply_electrical = v_apply_electrical,
    .restore_safe = v_restore_safe,
    .set_irq = v_set_irq,
    .set_debounce = v_set_debounce
};

static int vp_set_function(void *ctx, uint32_t pin, uint32_t function) {
    bh_gpio_virtual_t *v = (bh_gpio_virtual_t *)ctx;
    if (!pin_valid(v, pin)) return -SYS_EINVAL;
    v->pinctrl_calls++;
    if (v->disappeared) return -SYS_ENODEV;
    if (pin_masked(v->fail_function_mask, pin)) return -SYS_EIO;
    v->pinctrl_functions[pin] = function;
    return 0;
}

static int vp_apply_electrical(void *ctx, uint32_t pin,
                               const bh_gpio_pin_config_t *cfg) {
    bh_gpio_virtual_t *v = (bh_gpio_virtual_t *)ctx;
    if (!pin_valid(v, pin) || !cfg) return -SYS_EINVAL;
    v->pinctrl_calls++;
    if (v->disappeared) return -SYS_ENODEV;
    if (v->pinctrl_rollback_fail) return -SYS_EIO;
    if (pin_masked(v->unsupported_electrical_mask, pin)) return -SYS_ENOSYS;
    if (pin_masked(v->fail_pinctrl_electrical_once_mask, pin)) {
        v->fail_pinctrl_electrical_once_mask &= ~(1u << pin);
        return -SYS_EIO;
    }
    set_pin_bit(&v->pull_up_mask, pin, cfg->pull == BH_GPIO_PULL_UP);
    set_pin_bit(&v->pull_down_mask, pin, cfg->pull == BH_GPIO_PULL_DOWN);
    set_pin_bit(&v->hiz_mask, pin, cfg->pull == BH_GPIO_PULL_HIZ);
    set_pin_bit(&v->open_drain_mask, pin, cfg->open_drain);
    set_pin_bit(&v->active_low_mask, pin, cfg->active_low);
    return 0;
}

const bh_pinctrl_ops_t bh_gpio_virtual_pinctrl_ops = {
    .set_function = vp_set_function,
    .apply_electrical = vp_apply_electrical
};

int bh_gpio_virtual_init(bh_gpio_virtual_t *v,
                         const bh_gpio_virtual_config_t *cfg) {
    uint32_t i;
    if (!v || !cfg) return -SYS_EINVAL;
    if (cfg->num_pins == 0u || cfg->num_pins > BH_GPIO_VIRTUAL_MAX_PINS) {
        return -SYS_EINVAL;
    }
    v->cfg.num_pins = cfg->num_pins;
    v->cfg.capabilities = (cfg->capabilities != 0u) ? cfg->capabilities
                                                    : BH_GPIO_VIRTUAL_DEFAULT_CAPS;
    v->cfg.initial_input_mask = cfg->initial_input_mask;
    v->cfg.initial_output_mask = cfg->initial_output_mask;
    v->controller_id = 0u;
    v->registered = false;
    v->disappeared = false;
    v->input_levels = cfg->initial_input_mask;
    v->output_levels = cfg->initial_output_mask;
    v->direction_mask = 0u;
    v->pull_up_mask = 0u;
    v->pull_down_mask = 0u;
    v->hiz_mask = 0u;
    v->open_drain_mask = 0u;
    v->active_low_mask = 0u;
    for (i = 0; i < BH_GPIO_VIRTUAL_MAX_PINS; i++) {
        v->irq_triggers[i] = 0u;
        v->hw_debounce_ticks[i] = 0u;
        v->pinctrl_functions[i] = 0u;
    }
    v->unsupported_electrical_mask = 0u;
    v->fail_direction_mask = 0u;
    v->fail_electrical_mask = 0u;
    v->fail_electrical_once_mask = 0u;
    v->rollback_fail = false;
    v->pinctrl_rollback_fail = false;
    v->fail_function_mask = 0u;
    v->fail_pinctrl_electrical_once_mask = 0u;
    v->backend_calls = 0u;
    v->pinctrl_calls = 0u;
    return 0;
}

int bh_gpio_virtual_register(bh_gpio_virtual_t *v,
                             bh_gpio_controller_id_t *out_controller_id) {
    bh_gpio_controller_desc_t desc;
    int rc;
    if (!v || !v->cfg.num_pins) return -SYS_EINVAL;
    if (v->registered) return -SYS_EBUSY;
    desc.name = "gpio-virtual";
    desc.ctx = v;
    desc.ops = &g_virtual_ops;
    desc.num_pins = v->cfg.num_pins;
    desc.capabilities = v->cfg.capabilities;
    rc = bh_gpio_controller_register(&desc, &v->controller_id);
    if (rc) return rc;
    v->registered = true;
    if (out_controller_id) *out_controller_id = v->controller_id;
    return 0;
}

int bh_gpio_virtual_unregister(bh_gpio_virtual_t *v) {
    int rc;
    if (!v || !v->registered) return -SYS_EINVAL;
    rc = bh_gpio_controller_unregister(v->controller_id);
    v->registered = false;
    v->controller_id = 0u;
    return rc;
}

int bh_gpio_virtual_set_input_at(bh_gpio_virtual_t *v, uint32_t pin, bool level,
                                 uint32_t tick) {
    bool prev;
    uint32_t enabled;
    if (!pin_valid(v, pin)) return -SYS_EINVAL;
    if (v->disappeared) return -SYS_ENODEV;
    prev = pin_masked(v->input_levels, pin);
    set_pin_bit(&v->input_levels, pin, level);
    enabled = v->irq_triggers[pin];
    if (enabled == 0u) return 0;

    if (v->registered) {
        if (!prev && level && (enabled & BH_GPIO_TRIGGER_RISING)) {
            bh_gpio_event_irq_notify(v->controller_id, pin, BH_GPIO_TRIGGER_RISING, tick);
        }
        if (prev && !level && (enabled & BH_GPIO_TRIGGER_FALLING)) {
            bh_gpio_event_irq_notify(v->controller_id, pin, BH_GPIO_TRIGGER_FALLING, tick);
        }
        if (level && (enabled & BH_GPIO_TRIGGER_LEVEL_HIGH)) {
            bh_gpio_event_irq_notify(v->controller_id, pin, BH_GPIO_TRIGGER_LEVEL_HIGH, tick);
        }
        if (!level && (enabled & BH_GPIO_TRIGGER_LEVEL_LOW)) {
            bh_gpio_event_irq_notify(v->controller_id, pin, BH_GPIO_TRIGGER_LEVEL_LOW, tick);
        }
    }
    return 0;
}

int bh_gpio_virtual_get_input(const bh_gpio_virtual_t *v, uint32_t pin,
                              bool *out_level) {
    if (!pin_valid(v, pin) || !out_level) return -SYS_EINVAL;
    *out_level = pin_masked(v->input_levels, pin);
    return 0;
}

int bh_gpio_virtual_get_output(const bh_gpio_virtual_t *v, uint32_t pin,
                               bool *out_raw_level) {
    if (!pin_valid(v, pin) || !out_raw_level) return -SYS_EINVAL;
    *out_raw_level = pin_masked(v->output_levels, pin);
    return 0;
}

int bh_gpio_virtual_get_direction(const bh_gpio_virtual_t *v, uint32_t pin,
                                  bh_gpio_dir_t *out_dir) {
    if (!pin_valid(v, pin) || !out_dir) return -SYS_EINVAL;
    *out_dir = pin_masked(v->direction_mask, pin) ? BH_GPIO_DIR_OUTPUT
                                                  : BH_GPIO_DIR_INPUT;
    return 0;
}

int bh_gpio_virtual_simulate_bounce(bh_gpio_virtual_t *v, uint32_t pin,
                                    bool end_level, uint32_t bounce_count,
                                    uint32_t spacing_ticks, uint32_t *tick_io) {
    uint32_t tick;
    uint32_t i;
    bool cur;
    int rc;
    if (!pin_valid(v, pin) || !tick_io) return -SYS_EINVAL;
    if (spacing_ticks == 0u) spacing_ticks = 1u;
    tick = *tick_io;
    cur = pin_masked(v->input_levels, pin);
    for (i = 0; i < bounce_count; i++) {
        cur = !cur;
        rc = bh_gpio_virtual_set_input_at(v, pin, cur, tick);
        if (rc) return rc;
        tick += spacing_ticks;
    }
    if (cur != end_level) {
        rc = bh_gpio_virtual_set_input_at(v, pin, end_level, tick);
        if (rc) return rc;
        tick += spacing_ticks;
    }
    *tick_io = tick;
    return 0;
}

int bh_gpio_virtual_irq_burst(bh_gpio_virtual_t *v, uint32_t pin, uint32_t trigger,
                              uint32_t count, uint32_t spacing_ticks,
                              uint32_t start_tick) {
    uint32_t i;
    uint32_t tick = start_tick;
    if (!pin_valid(v, pin)) return -SYS_EINVAL;
    if (v->disappeared) return -SYS_ENODEV;
    if (v->registered) {
        for (i = 0; i < count; i++) {
            bh_gpio_event_irq_notify(v->controller_id, pin, trigger, tick);
            tick += spacing_ticks;
        }
    }
    return 0;
}

int bh_gpio_virtual_set_disappeared(bh_gpio_virtual_t *v, bool disappeared) {
    if (!v) return -SYS_EINVAL;
    v->disappeared = disappeared;
    return 0;
}

int bh_gpio_virtual_clear_injected_faults(bh_gpio_virtual_t *v) {
    if (!v) return -SYS_EINVAL;
    v->unsupported_electrical_mask = 0u;
    v->fail_direction_mask = 0u;
    v->fail_electrical_mask = 0u;
    v->fail_electrical_once_mask = 0u;
    v->rollback_fail = false;
    v->pinctrl_rollback_fail = false;
    v->fail_function_mask = 0u;
    v->fail_pinctrl_electrical_once_mask = 0u;
    return 0;
}
