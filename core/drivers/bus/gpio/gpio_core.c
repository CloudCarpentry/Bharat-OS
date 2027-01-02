#include "gpio_core.h"
#include "gpio_internal.h"
#include "../../core/device_registry.h"
#include "../../core/driver_registry.h"
#include "bharat/uapi/sys_errno.h"
#include <stddef.h>

/* ------------------------------------------------------------------------- */
/* Legacy driver registration shim (device registry baseline)                 */
/* ------------------------------------------------------------------------- */

static int gpio_probe(device_desc_t *dev) {
    if (!dev || dev->dev_class != CLASS_GPIO) return -1;
    return 0;
}

static void gpio_remove(device_desc_t *dev) {
    (void)dev;
}

static driver_desc_t gpio_driver = {
    .name = "gpio-generic",
    .supported_class = CLASS_GPIO,
    .match_compatible_id = "generic,gpio",
    .probe = gpio_probe,
    .remove = gpio_remove,
    .suspend = NULL,
    .resume = NULL,
    .reset = NULL,
    .fault = NULL
};

int gpio_core_init(void) {
    return driver_register(&gpio_driver);
}

int gpio_controller_register(device_desc_t *dev) {
    if (!dev) return -1;
    dev->dev_class = CLASS_GPIO;
    return device_register(dev);
}

/* ------------------------------------------------------------------------- */
/* Bounded controller registry and per-pin ownership records                  */
/* ------------------------------------------------------------------------- */

typedef struct {
    uint32_t state;          /* bh_gpio_pin_state_kind_t */
    uint32_t owner;
    uint32_t generation;
    uint32_t irq_triggers;
    uint8_t irq_enabled;
    uint8_t dir;
    uint8_t active_low;
    uint8_t pad;
    bh_gpio_pin_config_t cfg;
} gpio_pin_record_t;

typedef struct {
    bool active;
    bh_gpio_controller_id_t id;
    const char *name;
    void *ctx;
    const bh_gpio_controller_ops_t *ops;
    uint32_t num_pins;
    uint32_t capabilities;
} gpio_controller_slot_t;

static gpio_controller_slot_t g_controllers[BH_GPIO_MAX_CONTROLLERS];
static gpio_pin_record_t g_pins[BH_GPIO_MAX_CONTROLLERS][BH_GPIO_MAX_PINS_PER_CONTROLLER];
static uint32_t g_next_controller_id = 1u;

static int validate_direction(bh_gpio_dir_t dir) {
    if (dir != BH_GPIO_DIR_INPUT && dir != BH_GPIO_DIR_OUTPUT) return -SYS_EINVAL;
    return 0;
}

static int check_config_caps(uint32_t caps, const bh_gpio_pin_config_t *cfg) {
    if (!cfg) return -SYS_EINVAL;
    switch (cfg->pull) {
        case BH_GPIO_PULL_NONE:
            break;
        case BH_GPIO_PULL_UP:
            if (!(caps & BH_GPIO_CAP_PULL_UP)) return -SYS_ENOSYS;
            break;
        case BH_GPIO_PULL_DOWN:
            if (!(caps & BH_GPIO_CAP_PULL_DOWN)) return -SYS_ENOSYS;
            break;
        case BH_GPIO_PULL_HIZ:
            if (!(caps & BH_GPIO_CAP_HIZ)) return -SYS_ENOSYS;
            break;
        default:
            return -SYS_EINVAL;
    }
    switch (cfg->drive) {
        case BH_GPIO_DRIVE_DEFAULT:
            break;
        case BH_GPIO_DRIVE_LOW:
        case BH_GPIO_DRIVE_MEDIUM:
        case BH_GPIO_DRIVE_HIGH:
            if (!(caps & BH_GPIO_CAP_DRIVE_STRENGTH)) return -SYS_ENOSYS;
            break;
        default:
            return -SYS_EINVAL;
    }
    if (cfg->open_drain && !(caps & BH_GPIO_CAP_OPEN_DRAIN)) return -SYS_ENOSYS;
    return 0;
}

static bool config_electrically_default(const bh_gpio_pin_config_t *cfg) {
    return cfg->pull == BH_GPIO_PULL_NONE &&
           cfg->drive == BH_GPIO_DRIVE_DEFAULT &&
           !cfg->open_drain;
}

static void reset_all_state(void) {
    uint32_t c;
    uint32_t p;
    for (c = 0; c < BH_GPIO_MAX_CONTROLLERS; c++) {
        g_controllers[c].active = false;
        g_controllers[c].id = 0u;
        g_controllers[c].name = NULL;
        g_controllers[c].ctx = NULL;
        g_controllers[c].ops = NULL;
        g_controllers[c].num_pins = 0u;
        g_controllers[c].capabilities = 0u;
        for (p = 0; p < BH_GPIO_MAX_PINS_PER_CONTROLLER; p++) {
            gpio_pin_record_t *rec = &g_pins[c][p];
            rec->state = BH_GPIO_PIN_FREE;
            rec->owner = 0u;
            rec->generation = 0u;
            rec->irq_triggers = 0u;
            rec->irq_enabled = 0u;
            rec->dir = BH_GPIO_DIR_INPUT;
            rec->active_low = 0u;
            rec->pad = 0u;
            rec->cfg.pull = BH_GPIO_PULL_NONE;
            rec->cfg.drive = BH_GPIO_DRIVE_DEFAULT;
            rec->cfg.open_drain = false;
            rec->cfg.active_low = false;
        }
    }
    g_next_controller_id = 1u;
}

static bool ops_valid(const bh_gpio_controller_ops_t *ops) {
    if (!ops) return false;
    return ops->set_direction != NULL && ops->read_raw != NULL && ops->write_raw != NULL;
}

static int find_slot(bh_gpio_controller_id_t controller_id, uint32_t *out_slot) {
    uint32_t i;
    if (controller_id == 0u || !out_slot) return -SYS_EINVAL;
    for (i = 0; i < BH_GPIO_MAX_CONTROLLERS; i++) {
        if (g_controllers[i].active && g_controllers[i].id == controller_id) {
            *out_slot = i;
            return 0;
        }
    }
    return -SYS_ENODEV;
}

static int lookup_pin(bh_gpio_controller_id_t controller_id, uint32_t pin,
                      uint32_t *out_slot, uint32_t *out_pin_idx) {
    uint32_t slot = 0u;
    int rc = find_slot(controller_id, &slot);
    if (rc) return rc;
    if (pin >= g_controllers[slot].num_pins) return -SYS_EINVAL;
    if (out_slot) *out_slot = slot;
    if (out_pin_idx) *out_pin_idx = pin;
    return 0;
}

int bh_gpio_internal_controller_slot(bh_gpio_controller_id_t controller_id,
                                     uint32_t *out_slot) {
    uint32_t slot = 0u;
    int rc = find_slot(controller_id, &slot);
    if (rc) return rc;
    if (out_slot) *out_slot = slot;
    return 0;
}

int bh_gpio_internal_pin_in_range(bh_gpio_controller_id_t controller_id, uint32_t pin) {
    uint32_t slot = 0u;
    int rc = find_slot(controller_id, &slot);
    if (rc) return rc;
    if (pin >= g_controllers[slot].num_pins) return -SYS_EINVAL;
    return 0;
}

int bh_gpio_internal_capabilities(bh_gpio_controller_id_t controller_id,
                                  uint32_t *out_caps) {
    uint32_t slot = 0u;
    int rc = find_slot(controller_id, &slot);
    if (rc) return rc;
    if (!out_caps) return -SYS_EINVAL;
    *out_caps = g_controllers[slot].capabilities;
    return 0;
}

int bh_gpio_internal_num_pins(bh_gpio_controller_id_t controller_id,
                              uint32_t *out_num_pins) {
    uint32_t slot = 0u;
    int rc = find_slot(controller_id, &slot);
    if (rc) return rc;
    if (!out_num_pins) return -SYS_EINVAL;
    *out_num_pins = g_controllers[slot].num_pins;
    return 0;
}

int bh_gpio_internal_pin_state(bh_gpio_controller_id_t controller_id, uint32_t pin,
                               uint32_t *out_state, uint32_t *out_owner,
                               uint32_t *out_generation) {
    uint32_t slot = 0u;
    int rc = lookup_pin(controller_id, pin, &slot, NULL);
    if (rc) return rc;
    const gpio_pin_record_t *rec = &g_pins[slot][pin];
    if (out_state) *out_state = rec->state;
    if (out_owner) *out_owner = rec->owner;
    if (out_generation) *out_generation = rec->generation;
    return 0;
}

int bh_gpio_internal_pin_snapshot(bh_gpio_controller_id_t controller_id, uint32_t pin,
                                  bh_gpio_pin_snapshot_t *out) {
    uint32_t slot = 0u;
    int rc = lookup_pin(controller_id, pin, &slot, NULL);
    if (rc) return rc;
    if (!out) return -SYS_EINVAL;
    const gpio_pin_record_t *rec = &g_pins[slot][pin];
    out->state = rec->state;
    out->owner = rec->owner;
    out->generation = rec->generation;
    out->irq_triggers = rec->irq_triggers;
    out->irq_enabled = rec->irq_enabled != 0u;
    out->dir = (bh_gpio_dir_t)rec->dir;
    out->active_low = rec->active_low != 0u;
    out->cfg.pull = rec->cfg.pull;
    out->cfg.drive = rec->cfg.drive;
    out->cfg.open_drain = rec->cfg.open_drain;
    out->cfg.active_low = rec->cfg.active_low;
    return 0;
}

int bh_gpio_internal_try_hw_debounce(bh_gpio_controller_id_t controller_id,
                                     uint32_t pin, uint32_t interval_ticks,
                                     bool enable, bool *out_hw) {
    uint32_t slot = 0u;
    int rc;
    if (out_hw) *out_hw = false;
    rc = lookup_pin(controller_id, pin, &slot, NULL);
    if (rc) return rc;
    if (!(g_controllers[slot].capabilities & BH_GPIO_CAP_HW_DEBOUNCE)) return -SYS_ENOSYS;
    if (!g_controllers[slot].ops->set_debounce) return -SYS_ENOSYS;
    rc = g_controllers[slot].ops->set_debounce(g_controllers[slot].ctx, pin,
                                               interval_ticks, enable);
    if (rc != 0) return -SYS_ENOSYS;
    if (out_hw) *out_hw = true;
    return 0;
}

int bh_gpio_internal_claim_alt(bh_gpio_controller_id_t controller_id, uint32_t pin,
                               bh_gpio_owner_t owner, uint32_t *out_generation) {
    uint32_t slot = 0u;
    int rc;
    if (owner == 0u) return -SYS_EINVAL;
    rc = lookup_pin(controller_id, pin, &slot, NULL);
    if (rc) return rc;
    gpio_pin_record_t *rec = &g_pins[slot][pin];
    if (rec->state == BH_GPIO_PIN_FAULTED) return -SYS_EIO;
    if (rec->state == BH_GPIO_PIN_OWNED_GPIO) return -SYS_EBUSY;
    if (rec->state == BH_GPIO_PIN_OWNED_ALT) {
        if (rec->owner != owner) return -SYS_EBUSY;
        if (out_generation) *out_generation = rec->generation;
        return 0;
    }
    rec->generation++;
    if (rec->generation == 0u) rec->generation = 1u;
    rec->state = BH_GPIO_PIN_OWNED_ALT;
    rec->owner = owner;
    rec->irq_triggers = 0u;
    rec->irq_enabled = 0u;
    if (out_generation) *out_generation = rec->generation;
    return 0;
}

int bh_gpio_internal_release_alt(bh_gpio_controller_id_t controller_id, uint32_t pin,
                                 bh_gpio_owner_t owner) {
    uint32_t slot = 0u;
    int rc = lookup_pin(controller_id, pin, &slot, NULL);
    if (rc) return rc;
    gpio_pin_record_t *rec = &g_pins[slot][pin];
    if (rec->state != BH_GPIO_PIN_OWNED_ALT) return -SYS_ENOENT;
    if (rec->owner != owner) return -SYS_EPERM;
    rec->generation++;
    if (rec->generation == 0u) rec->generation = 1u;
    rec->state = BH_GPIO_PIN_FREE;
    rec->owner = 0u;
    rec->irq_triggers = 0u;
    rec->irq_enabled = 0u;
    return 0;
}

int bh_gpio_internal_mark_faulted(bh_gpio_controller_id_t controller_id, uint32_t pin) {
    uint32_t slot = 0u;
    int rc = lookup_pin(controller_id, pin, &slot, NULL);
    if (rc) return rc;
    gpio_pin_record_t *rec = &g_pins[slot][pin];
    rec->generation++;
    if (rec->generation == 0u) rec->generation = 1u;
    rec->state = BH_GPIO_PIN_FAULTED;
    rec->irq_triggers = 0u;
    rec->irq_enabled = 0u;
    return 0;
}

int bh_gpio_internal_clear_fault(bh_gpio_controller_id_t controller_id, uint32_t pin,
                                 bh_gpio_owner_t owner) {
    uint32_t slot = 0u;
    int rc = lookup_pin(controller_id, pin, &slot, NULL);
    if (rc) return rc;
    gpio_pin_record_t *rec = &g_pins[slot][pin];
    if (rec->state != BH_GPIO_PIN_FAULTED) return -SYS_EINVAL;
    if (owner == 0u) return -SYS_EINVAL;
    rec->generation++;
    if (rec->generation == 0u) rec->generation = 1u;
    rec->state = BH_GPIO_PIN_FREE;
    rec->owner = 0u;
    return 0;
}

/* ------------------------------------------------------------------------- */
/* Controller lifecycle                                                       */
/* ------------------------------------------------------------------------- */

int bh_gpio_controller_register(const bh_gpio_controller_desc_t *desc,
                                bh_gpio_controller_id_t *out_id) {
    uint32_t i;
    if (!desc || !desc->ops) return -SYS_EINVAL;
    if (!ops_valid(desc->ops)) return -SYS_EINVAL;
    if (desc->num_pins == 0u || desc->num_pins > BH_GPIO_MAX_PINS_PER_CONTROLLER) {
        return -SYS_EINVAL;
    }
    if ((desc->capabilities & (BH_GPIO_CAP_INPUT | BH_GPIO_CAP_OUTPUT)) == 0u) {
        return -SYS_EINVAL;
    }
    for (i = 0; i < BH_GPIO_MAX_CONTROLLERS; i++) {
        if (!g_controllers[i].active) {
            gpio_controller_slot_t *slot = &g_controllers[i];
            uint32_t p;
            if (g_next_controller_id == 0u) g_next_controller_id = 1u;
            slot->active = true;
            slot->id = g_next_controller_id++;
            slot->name = desc->name;
            slot->ctx = desc->ctx;
            slot->ops = desc->ops;
            slot->num_pins = desc->num_pins;
            slot->capabilities = desc->capabilities;
            for (p = 0; p < BH_GPIO_MAX_PINS_PER_CONTROLLER; p++) {
                gpio_pin_record_t *rec = &g_pins[i][p];
                rec->state = BH_GPIO_PIN_FREE;
                rec->owner = 0u;
                rec->generation = 0u;
                rec->irq_triggers = 0u;
                rec->irq_enabled = 0u;
                rec->dir = BH_GPIO_DIR_INPUT;
                rec->active_low = 0u;
                rec->cfg.pull = BH_GPIO_PULL_NONE;
                rec->cfg.drive = BH_GPIO_DRIVE_DEFAULT;
                rec->cfg.open_drain = false;
                rec->cfg.active_low = false;
            }
            if (out_id) *out_id = slot->id;
            return 0;
        }
    }
    return -SYS_ENOSPC;
}

int bh_gpio_controller_unregister(bh_gpio_controller_id_t controller_id) {
    uint32_t slot = 0u;
    uint32_t p;
    int rc = find_slot(controller_id, &slot);
    if (rc) return rc;
    for (p = 0; p < g_controllers[slot].num_pins; p++) {
        gpio_pin_record_t *rec = &g_pins[slot][p];
        rec->generation++;
        if (rec->generation == 0u) rec->generation = 1u;
        rec->state = BH_GPIO_PIN_FREE;
        rec->owner = 0u;
        rec->irq_triggers = 0u;
        rec->irq_enabled = 0u;
        rec->dir = BH_GPIO_DIR_INPUT;
    }
    g_controllers[slot].active = false;
    g_controllers[slot].id = 0u;
    g_controllers[slot].name = NULL;
    g_controllers[slot].ctx = NULL;
    g_controllers[slot].ops = NULL;
    g_controllers[slot].num_pins = 0u;
    g_controllers[slot].capabilities = 0u;
    return 0;
}

int bh_gpio_controller_get_info(bh_gpio_controller_id_t controller_id,
                                bh_gpio_controller_info_t *out_info) {
    uint32_t slot = 0u;
    uint32_t owned = 0u;
    uint32_t p;
    int rc = find_slot(controller_id, &slot);
    if (rc) return rc;
    if (!out_info) return -SYS_EINVAL;
    for (p = 0; p < g_controllers[slot].num_pins; p++) {
        if (g_pins[slot][p].state != BH_GPIO_PIN_FREE) owned++;
    }
    out_info->controller_id = g_controllers[slot].id;
    out_info->name = g_controllers[slot].name;
    out_info->num_pins = g_controllers[slot].num_pins;
    out_info->capabilities = g_controllers[slot].capabilities;
    out_info->owned_pins = owned;
    return 0;
}

int bh_gpio_controller_get_capabilities(bh_gpio_controller_id_t controller_id,
                                        uint32_t *out_caps) {
    return bh_gpio_internal_capabilities(controller_id, out_caps);
}

int bh_gpio_controller_count(uint32_t *out_active, uint32_t *out_capacity) {
    uint32_t i;
    uint32_t active = 0u;
    for (i = 0; i < BH_GPIO_MAX_CONTROLLERS; i++) {
        if (g_controllers[i].active) active++;
    }
    if (out_active) *out_active = active;
    if (out_capacity) *out_capacity = BH_GPIO_MAX_CONTROLLERS;
    return 0;
}

int bh_gpio_pin_is_available(bh_gpio_controller_id_t controller_id, uint32_t pin,
                             bool *out_available) {
    uint32_t slot = 0u;
    int rc = lookup_pin(controller_id, pin, &slot, NULL);
    if (rc) return rc;
    if (!out_available) return -SYS_EINVAL;
    *out_available = (g_pins[slot][pin].state == BH_GPIO_PIN_FREE);
    return 0;
}

int bh_gpio_pin_get_generation(bh_gpio_controller_id_t controller_id, uint32_t pin,
                               uint32_t *out_generation) {
    uint32_t slot = 0u;
    int rc = lookup_pin(controller_id, pin, &slot, NULL);
    if (rc) return rc;
    if (!out_generation) return -SYS_EINVAL;
    *out_generation = g_pins[slot][pin].generation;
    return 0;
}

/* ------------------------------------------------------------------------- */
/* Pin ownership and ownership-checked operations                             */
/* ------------------------------------------------------------------------- */

static int validate_handle(const bh_gpio_handle_t *handle, uint32_t *out_slot,
                           gpio_pin_record_t **out_rec) {
    uint32_t slot = 0u;
    int rc;
    if (!handle) return -SYS_EINVAL;
    if (handle->controller_id == 0u || handle->owner == 0u) return -SYS_ENOENT;
    rc = lookup_pin(handle->controller_id, handle->pin, &slot, NULL);
    if (rc) return rc;
    gpio_pin_record_t *rec = &g_pins[slot][handle->pin];
    if (rec->state != BH_GPIO_PIN_OWNED_GPIO) return -SYS_ENOENT;
    if (handle->generation != rec->generation) return -SYS_ENOENT;
    if (handle->owner != rec->owner) return -SYS_EPERM;
    if (handle->owner == 0u) return -SYS_EINVAL;
    if (out_slot) *out_slot = slot;
    if (out_rec) *out_rec = rec;
    return 0;
}

int bh_gpio_handle_is_valid(const bh_gpio_handle_t *handle, bool *out_valid) {
    int rc;
    if (!out_valid) return -SYS_EINVAL;
    rc = validate_handle(handle, NULL, NULL);
    *out_valid = (rc == 0);
    return 0;
}

int bh_gpio_pin_acquire(bh_gpio_controller_id_t controller_id, uint32_t pin,
                        bh_gpio_owner_t owner, const bh_gpio_pin_config_t *cfg,
                        bh_gpio_handle_t *out_handle) {
    uint32_t slot = 0u;
    int rc;
    if (out_handle == NULL) return -SYS_EINVAL;
    if (owner == 0u) return -SYS_EINVAL;
    rc = lookup_pin(controller_id, pin, &slot, NULL);
    if (rc) return rc;
    gpio_pin_record_t *rec = &g_pins[slot][pin];
    if (rec->state == BH_GPIO_PIN_FAULTED) return -SYS_EIO;
    if (rec->state != BH_GPIO_PIN_FREE) return -SYS_EBUSY;

    bh_gpio_pin_config_t eff;
    if (cfg) {
        eff.pull = cfg->pull;
        eff.drive = cfg->drive;
        eff.open_drain = cfg->open_drain;
        eff.active_low = cfg->active_low;
    } else {
        eff.pull = BH_GPIO_PULL_NONE;
        eff.drive = BH_GPIO_DRIVE_DEFAULT;
        eff.open_drain = false;
        eff.active_low = false;
    }
    rc = check_config_caps(g_controllers[slot].capabilities, &eff);
    if (rc) return rc;
    if (!config_electrically_default(&eff)) {
        if (!g_controllers[slot].ops->apply_electrical) return -SYS_ENOSYS;
        rc = g_controllers[slot].ops->apply_electrical(g_controllers[slot].ctx, pin, &eff);
        if (rc) return rc < 0 ? rc : -SYS_EIO;
    }
    rc = g_controllers[slot].ops->set_direction(g_controllers[slot].ctx, pin,
                                                BH_GPIO_DIR_INPUT);
    if (rc) {
        if (!config_electrically_default(&eff) &&
            g_controllers[slot].ops->restore_safe) {
            (void)g_controllers[slot].ops->restore_safe(g_controllers[slot].ctx, pin);
        }
        return rc < 0 ? rc : -SYS_EIO;
    }

    rec->generation++;
    if (rec->generation == 0u) rec->generation = 1u;
    rec->state = BH_GPIO_PIN_OWNED_GPIO;
    rec->owner = owner;
    rec->irq_triggers = 0u;
    rec->irq_enabled = 0u;
    rec->dir = BH_GPIO_DIR_INPUT;
    rec->active_low = eff.active_low ? 1u : 0u;
    rec->cfg.pull = eff.pull;
    rec->cfg.drive = eff.drive;
    rec->cfg.open_drain = eff.open_drain;
    rec->cfg.active_low = eff.active_low;

    out_handle->controller_id = controller_id;
    out_handle->pin = pin;
    out_handle->generation = rec->generation;
    out_handle->owner = owner;
    return 0;
}

int bh_gpio_pin_release(bh_gpio_handle_t *handle) {
    uint32_t slot = 0u;
    gpio_pin_record_t *rec = NULL;
    int rc;
    if (!handle) return -SYS_EINVAL;
    rc = validate_handle(handle, &slot, &rec);
    if (rc) return rc;

    /* Restore a safe input state. If the backend cannot guarantee rollback,
     * mark the pin faulted instead of pretending it is free and safe. */
    {
        const bh_gpio_controller_ops_t *ops = g_controllers[slot].ops;
        int restore_rc = 0;
        if (ops->restore_safe) {
            restore_rc = ops->restore_safe(g_controllers[slot].ctx, handle->pin);
        } else {
            restore_rc = ops->set_direction(g_controllers[slot].ctx, handle->pin,
                                            BH_GPIO_DIR_INPUT);
            if (!restore_rc && !config_electrically_default(&rec->cfg) &&
                ops->apply_electrical) {
                bh_gpio_pin_config_t safe;
                safe.pull = BH_GPIO_PULL_NONE;
                safe.drive = BH_GPIO_DRIVE_DEFAULT;
                safe.open_drain = false;
                safe.active_low = false;
                restore_rc = ops->apply_electrical(g_controllers[slot].ctx,
                                                   handle->pin, &safe);
            }
        }
        rec->irq_triggers = 0u;
        rec->irq_enabled = 0u;
        rec->owner = 0u;
        rec->dir = BH_GPIO_DIR_INPUT;
        rec->active_low = 0u;
        rec->cfg.pull = BH_GPIO_PULL_NONE;
        rec->cfg.drive = BH_GPIO_DRIVE_DEFAULT;
        rec->cfg.open_drain = false;
        rec->cfg.active_low = false;
        rec->generation++;
        if (rec->generation == 0u) rec->generation = 1u;
        rec->state = (restore_rc == 0) ? BH_GPIO_PIN_FREE : BH_GPIO_PIN_FAULTED;
        handle->controller_id = 0u;
        handle->pin = 0u;
        handle->generation = 0u;
        handle->owner = 0u;
        if (restore_rc != 0) return restore_rc < 0 ? restore_rc : -SYS_EIO;
    }
    return 0;
}

int bh_gpio_pin_set_direction(const bh_gpio_handle_t *handle, bh_gpio_dir_t dir) {
    uint32_t slot = 0u;
    gpio_pin_record_t *rec = NULL;
    int rc;
    rc = validate_direction(dir);
    if (rc) return rc;
    rc = validate_handle(handle, &slot, &rec);
    if (rc) return rc;
    uint32_t caps = g_controllers[slot].capabilities;
    if (dir == BH_GPIO_DIR_INPUT && !(caps & BH_GPIO_CAP_INPUT)) return -SYS_ENOSYS;
    if (dir == BH_GPIO_DIR_OUTPUT && !(caps & BH_GPIO_CAP_OUTPUT)) return -SYS_ENOSYS;
    rc = g_controllers[slot].ops->set_direction(g_controllers[slot].ctx, handle->pin, dir);
    if (rc) return rc < 0 ? rc : -SYS_EIO;
    rec->dir = (uint8_t)dir;
    return 0;
}

int bh_gpio_pin_read(const bh_gpio_handle_t *handle, bool *out_logical_level) {
    uint32_t slot = 0u;
    gpio_pin_record_t *rec = NULL;
    uint32_t raw = 0u;
    int rc;
    if (!out_logical_level) return -SYS_EINVAL;
    rc = validate_handle(handle, &slot, &rec);
    if (rc) return rc;
    rc = g_controllers[slot].ops->read_raw(g_controllers[slot].ctx, handle->pin, &raw);
    if (rc) return rc < 0 ? rc : -SYS_EIO;
    *out_logical_level = ((raw != 0u) != (rec->active_low != 0u));
    return 0;
}

int bh_gpio_pin_write(const bh_gpio_handle_t *handle, bool logical_level) {
    uint32_t slot = 0u;
    gpio_pin_record_t *rec = NULL;
    int rc;
    rc = validate_handle(handle, &slot, &rec);
    if (rc) return rc;
    if (rec->dir != (uint8_t)BH_GPIO_DIR_OUTPUT) return -SYS_EPERM;
    if (!(g_controllers[slot].capabilities & BH_GPIO_CAP_OUTPUT)) return -SYS_ENOSYS;
    uint32_t raw = (logical_level != (rec->active_low != 0u)) ? 1u : 0u;
    rc = g_controllers[slot].ops->write_raw(g_controllers[slot].ctx, handle->pin, raw);
    if (rc) return rc < 0 ? rc : -SYS_EIO;
    return 0;
}

int bh_gpio_pin_init_output(const bh_gpio_handle_t *handle, bool initial_logical_level) {
    uint32_t slot = 0u;
    gpio_pin_record_t *rec = NULL;
    uint32_t raw;
    int rc;
    rc = validate_handle(handle, &slot, &rec);
    if (rc) return rc;
    if (!(g_controllers[slot].capabilities & BH_GPIO_CAP_OUTPUT)) return -SYS_ENOSYS;
    raw = (initial_logical_level != (rec->active_low != 0u)) ? 1u : 0u;
    /* Set the output latch before enabling the output driver. */
    rc = g_controllers[slot].ops->write_raw(g_controllers[slot].ctx, handle->pin, raw);
    if (rc) return rc < 0 ? rc : -SYS_EIO;
    rc = g_controllers[slot].ops->set_direction(g_controllers[slot].ctx, handle->pin,
                                                BH_GPIO_DIR_OUTPUT);
    if (rc) return rc < 0 ? rc : -SYS_EIO;
    rec->dir = (uint8_t)BH_GPIO_DIR_OUTPUT;
    return 0;
}

int bh_gpio_pin_set_config(const bh_gpio_handle_t *handle,
                           const bh_gpio_pin_config_t *cfg) {
    uint32_t slot = 0u;
    gpio_pin_record_t *rec = NULL;
    int rc;
    if (!cfg) return -SYS_EINVAL;
    rc = validate_handle(handle, &slot, &rec);
    if (rc) return rc;
    rc = check_config_caps(g_controllers[slot].capabilities, cfg);
    if (rc) return rc;
    if (!config_electrically_default(cfg)) {
        if (!g_controllers[slot].ops->apply_electrical) return -SYS_ENOSYS;
        rc = g_controllers[slot].ops->apply_electrical(g_controllers[slot].ctx,
                                                       handle->pin, cfg);
        if (rc) return rc < 0 ? rc : -SYS_EIO;
    }
    rec->cfg.pull = cfg->pull;
    rec->cfg.drive = cfg->drive;
    rec->cfg.open_drain = cfg->open_drain;
    rec->cfg.active_low = cfg->active_low;
    rec->active_low = cfg->active_low ? 1u : 0u;
    return 0;
}

int bh_gpio_pin_get_config(const bh_gpio_handle_t *handle,
                           bh_gpio_pin_config_t *out_cfg) {
    gpio_pin_record_t *rec = NULL;
    int rc;
    if (!out_cfg) return -SYS_EINVAL;
    rc = validate_handle(handle, NULL, &rec);
    if (rc) return rc;
    out_cfg->pull = rec->cfg.pull;
    out_cfg->drive = rec->cfg.drive;
    out_cfg->open_drain = rec->cfg.open_drain;
    out_cfg->active_low = rec->cfg.active_low;
    return 0;
}

int bh_gpio_pin_set_irq(const bh_gpio_handle_t *handle, uint32_t trigger_mask,
                        bool enable) {
    uint32_t slot = 0u;
    gpio_pin_record_t *rec = NULL;
    uint32_t caps;
    int rc;
    rc = validate_handle(handle, &slot, &rec);
    if (rc) return rc;
    if (!handle) return -SYS_EINVAL;
    caps = g_controllers[slot].capabilities;
    if (enable) {
        const uint32_t edge_mask = (1u << 0) | (1u << 1); /* rising | falling */
        const uint32_t level_mask = (1u << 2) | (1u << 3); /* high | low */
        if (trigger_mask == 0u) return -SYS_EINVAL;
        if ((trigger_mask & edge_mask) && !(caps & BH_GPIO_CAP_IRQ_EDGE)) return -SYS_ENOSYS;
        if ((trigger_mask & level_mask) && !(caps & BH_GPIO_CAP_IRQ_LEVEL)) return -SYS_ENOSYS;
        if ((trigger_mask & ~(edge_mask | level_mask)) != 0u) return -SYS_EINVAL;
    }
    if (!g_controllers[slot].ops->set_irq) {
        if (enable) return -SYS_ENOSYS;
        rec->irq_triggers = 0u;
        rec->irq_enabled = 0u;
        return 0;
    }
    rc = g_controllers[slot].ops->set_irq(g_controllers[slot].ctx, handle->pin,
                                          enable ? trigger_mask : 0u, enable);
    if (rc) return rc < 0 ? rc : -SYS_EIO;
    rec->irq_triggers = enable ? trigger_mask : 0u;
    rec->irq_enabled = enable ? 1u : 0u;
    return 0;
}

int bh_gpio_core_get_footprint(uint32_t *out_total, uint32_t *out_per_controller,
                               uint32_t *out_per_pin) {
    if (out_total) {
        *out_total = (uint32_t)(sizeof(g_controllers) + sizeof(g_pins));
    }
    if (out_per_controller) {
        *out_per_controller = (uint32_t)sizeof(gpio_controller_slot_t);
    }
    if (out_per_pin) {
        *out_per_pin = (uint32_t)sizeof(gpio_pin_record_t);
    }
    return 0;
}

/* Global initializer: clears framework state. Registration is boot-time or
 * protected by the board GPIO lock. */
int bh_gpio_core_reset(void) {
    reset_all_state();
    return 0;
}
