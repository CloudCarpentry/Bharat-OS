#include "gpio_debounce.h"
#include "gpio_internal.h"
#include "bharat/uapi/sys_errno.h"
#include <stddef.h>

static bh_gpio_debounce_state_t g_debounce[BH_GPIO_MAX_CONTROLLERS]
                                             [BH_GPIO_MAX_PINS_PER_CONTROLLER];

static int resolve_pin(bh_gpio_controller_id_t controller_id, uint32_t pin,
                       uint32_t *out_slot) {
    uint32_t slot = 0u;
    int rc = bh_gpio_internal_controller_slot(controller_id, &slot);
    if (rc) return rc;
    if (pin >= BH_GPIO_MAX_PINS_PER_CONTROLLER) return -SYS_EINVAL;
    if (bh_gpio_internal_pin_in_range(controller_id, pin) != 0) return -SYS_EINVAL;
    if (out_slot) *out_slot = slot;
    return 0;
}

static void clear_state(bh_gpio_debounce_state_t *st) {
    st->candidate_since = 0u;
    st->interval_ticks = 0u;
    st->controller_id = 0u;
    st->pin = 0u;
    st->enabled = 0u;
    st->initialized = 0u;
    st->stable_level = 0u;
    st->candidate_level = 0u;
    st->pending = 0u;
    st->hw_active = 0u;
    st->reserved[0] = 0u;
    st->reserved[1] = 0u;
}

int gpio_debounce_init(void) {
    return bh_gpio_debounce_reset_all();
}

int bh_gpio_debounce_reset_all(void) {
    uint32_t c;
    uint32_t p;
    for (c = 0; c < BH_GPIO_MAX_CONTROLLERS; c++) {
        for (p = 0; p < BH_GPIO_MAX_PINS_PER_CONTROLLER; p++) {
            clear_state(&g_debounce[c][p]);
        }
    }
    return 0;
}

int bh_gpio_debounce_configure(bh_gpio_controller_id_t controller_id, uint32_t pin,
                               uint32_t interval_ticks, bool enabled) {
    uint32_t slot = 0u;
    int rc = resolve_pin(controller_id, pin, &slot);
    if (rc) return rc;
    bh_gpio_debounce_state_t *st = &g_debounce[slot][pin];
    st->controller_id = controller_id;
    st->pin = pin;
    st->enabled = enabled ? 1u : 0u;
    st->interval_ticks = interval_ticks;
    st->pending = 0u;
    st->hw_active = 0u;

    if (enabled && interval_ticks > 0u) {
        bool hw = false;
        /* Hardware debounce is optional; the controller may reject it and the
         * software engine still guarantees the configured interval. */
        if (bh_gpio_internal_try_hw_debounce(controller_id, pin, interval_ticks,
                                             true, &hw) == 0 && hw) {
            st->hw_active = 1u;
        }
    } else if (!enabled) {
        bool hw = false;
        (void)bh_gpio_internal_try_hw_debounce(controller_id, pin, 0u, false, &hw);
    }
    return 0;
}

int bh_gpio_debounce_reset(bh_gpio_controller_id_t controller_id, uint32_t pin,
                           bool initial_level) {
    uint32_t slot = 0u;
    int rc = resolve_pin(controller_id, pin, &slot);
    if (rc) return rc;
    bh_gpio_debounce_state_t *st = &g_debounce[slot][pin];
    st->controller_id = controller_id;
    st->pin = pin;
    st->initialized = 1u;
    st->pending = 0u;
    st->stable_level = initial_level ? 1u : 0u;
    st->candidate_level = st->stable_level;
    st->candidate_since = 0u;
    return 0;
}

int bh_gpio_debounce_get_state(bh_gpio_controller_id_t controller_id, uint32_t pin,
                               bh_gpio_debounce_state_t *out_state) {
    uint32_t slot = 0u;
    int rc;
    if (!out_state) return -SYS_EINVAL;
    rc = resolve_pin(controller_id, pin, &slot);
    if (rc) return rc;
    const bh_gpio_debounce_state_t *st = &g_debounce[slot][pin];
    out_state->candidate_since = st->candidate_since;
    out_state->interval_ticks = st->interval_ticks;
    out_state->controller_id = st->controller_id;
    out_state->pin = st->pin;
    out_state->enabled = st->enabled;
    out_state->initialized = st->initialized;
    out_state->stable_level = st->stable_level;
    out_state->candidate_level = st->candidate_level;
    out_state->pending = st->pending;
    out_state->hw_active = st->hw_active;
    out_state->reserved[0] = 0u;
    out_state->reserved[1] = 0u;
    return 0;
}

int bh_gpio_debounce_feed(bh_gpio_controller_id_t controller_id, uint32_t pin,
                          bool raw_level, uint32_t now, bool *out_stable_level,
                          bool *out_changed) {
    uint32_t slot = 0u;
    int rc = resolve_pin(controller_id, pin, &slot);
    if (rc) return rc;
    bh_gpio_debounce_state_t *st = &g_debounce[slot][pin];
    bool changed = false;
    uint8_t level = raw_level ? 1u : 0u;

    if (!st->initialized) {
        st->initialized = 1u;
        st->stable_level = level;
        st->candidate_level = level;
        st->candidate_since = now;
        st->pending = 0u;
    } else if (!st->enabled || st->hw_active) {
        if (st->stable_level != level) {
            st->stable_level = level;
            changed = true;
        }
        st->candidate_level = level;
        st->candidate_since = now;
        st->pending = 0u;
    } else if (level == st->stable_level) {
        /* Back to the accepted level: cancel any pending transition. */
        st->pending = 0u;
        st->candidate_level = level;
        st->candidate_since = now;
    } else if (!st->pending || level != st->candidate_level) {
        /* First observation of a new level, or a rapid transition. Restart. */
        st->candidate_level = level;
        st->candidate_since = now;
        st->pending = 1u;
    } else {
        /* Same candidate level: accept only after the full interval. */
        uint32_t elapsed = now - st->candidate_since;
        if (elapsed >= st->interval_ticks) {
            st->stable_level = level;
            st->pending = 0u;
            changed = true;
        }
    }
    if (out_stable_level) *out_stable_level = st->stable_level != 0u;
    if (out_changed) *out_changed = changed;
    return 0;
}

int bh_gpio_debounce_poll(const bh_gpio_handle_t *handle, uint32_t now,
                          bool *out_stable_level, bool *out_changed) {
    bool raw = false;
    int rc;
    if (!handle) return -SYS_EINVAL;
    rc = bh_gpio_pin_read(handle, &raw);
    if (rc) return rc;
    return bh_gpio_debounce_feed(handle->controller_id, handle->pin, raw, now,
                                 out_stable_level, out_changed);
}

uint32_t bh_gpio_debounce_footprint(void) {
    return (uint32_t)sizeof(g_debounce);
}
