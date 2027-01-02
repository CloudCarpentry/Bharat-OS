#include "pinctrl_core.h"
#include "gpio_internal.h"
#include "../../core/device_registry.h"
#include "../../core/driver_registry.h"
#include "bharat/uapi/sys_errno.h"
#include <stddef.h>

/* ------------------------------------------------------------------------- */
/* Legacy driver registration shim                                            */
/* ------------------------------------------------------------------------- */

static int pinctrl_probe(device_desc_t *dev) {
    if (!dev || dev->dev_class != CLASS_PINCTRL) return -1;
    return 0;
}

static void pinctrl_remove(device_desc_t *dev) {
    (void)dev;
}

static driver_desc_t pinctrl_driver = {
    .name = "pinctrl-generic",
    .supported_class = CLASS_PINCTRL,
    .match_compatible_id = "generic,pinctrl",
    .probe = pinctrl_probe,
    .remove = pinctrl_remove
};

int pinctrl_core_init(void) {
    return driver_register(&pinctrl_driver);
}

int pinctrl_controller_register(device_desc_t *dev) {
    if (!dev) return -1;
    dev->dev_class = CLASS_PINCTRL;
    return device_register(dev);
}

/* ------------------------------------------------------------------------- */
/* Portable pin controller engine                                             */
/* ------------------------------------------------------------------------- */

typedef struct {
    bool claimed;          /* alternate-function claim held */
    bool configured;       /* shadow config is valid */
    bool faulted;          /* rollback could not be guaranteed */
    uint32_t owner;
    uint32_t claim_generation;
    bh_pinmux_config_t applied;
} pinctrl_pin_t;

typedef struct {
    bool active;
    bh_pinctrl_id_t id;
    const char *name;
    void *ctx;
    const bh_pinctrl_ops_t *ops;
    uint32_t num_pins;
    uint32_t num_functions;
    uint32_t capabilities;
    bh_gpio_controller_id_t gpio_controller_id;
    pinctrl_pin_t pins[BH_GPIO_MAX_PINS_PER_CONTROLLER];
} pinctrl_slot_t;

static pinctrl_slot_t g_pinctrl[BH_GPIO_MAX_PINCTRL_CONTROLLERS];
static uint32_t g_next_pinctrl_id = 1u;

bh_pinmux_config_t bh_pinmux_safe_default(void) {
    bh_pinmux_config_t cfg;
    cfg.function = BH_PINMUX_FUNCTION_GPIO;
    cfg.electrical.pull = BH_GPIO_PULL_NONE;
    cfg.electrical.drive = BH_GPIO_DRIVE_DEFAULT;
    cfg.electrical.open_drain = false;
    cfg.electrical.active_low = false;
    return cfg;
}

static void reset_pin(pinctrl_pin_t *p) {
    p->claimed = false;
    p->configured = false;
    p->faulted = false;
    p->owner = 0u;
    p->claim_generation = 0u;
    p->applied.function = BH_PINMUX_FUNCTION_GPIO;
    p->applied.electrical.pull = BH_GPIO_PULL_NONE;
    p->applied.electrical.drive = BH_GPIO_DRIVE_DEFAULT;
    p->applied.electrical.open_drain = false;
    p->applied.electrical.active_low = false;
}

int bh_pinctrl_reset(void) {
    uint32_t c;
    uint32_t p;
    for (c = 0; c < BH_GPIO_MAX_PINCTRL_CONTROLLERS; c++) {
        g_pinctrl[c].active = false;
        g_pinctrl[c].id = 0u;
        g_pinctrl[c].name = NULL;
        g_pinctrl[c].ctx = NULL;
        g_pinctrl[c].ops = NULL;
        g_pinctrl[c].num_pins = 0u;
        g_pinctrl[c].num_functions = 0u;
        g_pinctrl[c].capabilities = 0u;
        g_pinctrl[c].gpio_controller_id = 0u;
        for (p = 0; p < BH_GPIO_MAX_PINS_PER_CONTROLLER; p++) {
            reset_pin(&g_pinctrl[c].pins[p]);
        }
    }
    g_next_pinctrl_id = 1u;
    return 0;
}

uint32_t bh_pinctrl_footprint(void) {
    return (uint32_t)sizeof(g_pinctrl);
}

static int find_pinctrl(bh_pinctrl_id_t id, uint32_t *out_slot) {
    uint32_t i;
    if (id == 0u || !out_slot) return -SYS_EINVAL;
    for (i = 0; i < BH_GPIO_MAX_PINCTRL_CONTROLLERS; i++) {
        if (g_pinctrl[i].active && g_pinctrl[i].id == id) {
            *out_slot = i;
            return 0;
        }
    }
    return -SYS_ENODEV;
}

static int check_electrical_caps(uint32_t caps, const bh_gpio_pin_config_t *cfg) {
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

static bool electrical_default(const bh_gpio_pin_config_t *cfg) {
    return cfg->pull == BH_GPIO_PULL_NONE &&
           cfg->drive == BH_GPIO_DRIVE_DEFAULT &&
           !cfg->open_drain && !cfg->active_low;
}

int bh_pinctrl_controller_register(const bh_pinctrl_desc_t *desc,
                                   bh_pinctrl_id_t *out_id) {
    uint32_t i;
    if (!desc || !desc->ops || !desc->ops->set_function) return -SYS_EINVAL;
    if (desc->num_pins == 0u || desc->num_pins > BH_GPIO_MAX_PINS_PER_CONTROLLER) {
        return -SYS_EINVAL;
    }
    if (desc->num_functions == 0u ||
        desc->num_functions > (BH_GPIO_MAX_PIN_FUNCTIONS + 1u)) {
        return -SYS_EINVAL;
    }
    if (desc->gpio_controller_id != 0u) {
        uint32_t global_pins = 0u;
        if (bh_gpio_internal_num_pins(desc->gpio_controller_id, &global_pins) != 0) {
            return -SYS_ENODEV;
        }
        if (desc->num_pins > global_pins) return -SYS_EINVAL;
    }
    for (i = 0; i < BH_GPIO_MAX_PINCTRL_CONTROLLERS; i++) {
        if (!g_pinctrl[i].active) {
            pinctrl_slot_t *slot = &g_pinctrl[i];
            uint32_t p;
            if (g_next_pinctrl_id == 0u) g_next_pinctrl_id = 1u;
            slot->active = true;
            slot->id = g_next_pinctrl_id++;
            slot->name = desc->name;
            slot->ctx = desc->ctx;
            slot->ops = desc->ops;
            slot->num_pins = desc->num_pins;
            slot->num_functions = desc->num_functions;
            slot->capabilities = desc->capabilities;
            slot->gpio_controller_id = desc->gpio_controller_id;
            for (p = 0; p < BH_GPIO_MAX_PINS_PER_CONTROLLER; p++) {
                reset_pin(&slot->pins[p]);
            }
            if (out_id) *out_id = slot->id;
            return 0;
        }
    }
    return -SYS_ENOSPC;
}

int bh_pinctrl_controller_unregister(bh_pinctrl_id_t pinctrl_id) {
    uint32_t c = 0u;
    uint32_t p;
    int rc = find_pinctrl(pinctrl_id, &c);
    if (rc) return rc;
    for (p = 0; p < g_pinctrl[c].num_pins; p++) {
        pinctrl_pin_t *pin = &g_pinctrl[c].pins[p];
        if (pin->claimed && g_pinctrl[c].gpio_controller_id != 0u) {
            (void)bh_gpio_internal_release_alt(g_pinctrl[c].gpio_controller_id, p,
                                               pin->owner);
        }
        reset_pin(pin);
    }
    g_pinctrl[c].active = false;
    g_pinctrl[c].id = 0u;
    g_pinctrl[c].name = NULL;
    g_pinctrl[c].ctx = NULL;
    g_pinctrl[c].ops = NULL;
    g_pinctrl[c].num_pins = 0u;
    g_pinctrl[c].num_functions = 0u;
    g_pinctrl[c].capabilities = 0u;
    g_pinctrl[c].gpio_controller_id = 0u;
    return 0;
}

int bh_pinctrl_controller_get_info(bh_pinctrl_id_t pinctrl_id,
                                   bh_pinctrl_info_t *out_info) {
    uint32_t c = 0u;
    int rc = find_pinctrl(pinctrl_id, &c);
    if (rc) return rc;
    if (!out_info) return -SYS_EINVAL;
    out_info->id = g_pinctrl[c].id;
    out_info->name = g_pinctrl[c].name;
    out_info->num_pins = g_pinctrl[c].num_pins;
    out_info->num_functions = g_pinctrl[c].num_functions;
    out_info->capabilities = g_pinctrl[c].capabilities;
    out_info->gpio_controller_id = g_pinctrl[c].gpio_controller_id;
    return 0;
}

/* Check whether the linked GPIO controller currently lets us own/config pin. */
static int check_gpio_claim_conflict(const pinctrl_slot_t *slot, uint32_t pin,
                                     bh_gpio_owner_t owner) {
    uint32_t state = 0u;
    uint32_t g_owner = 0u;
    int rc;
    if (slot->gpio_controller_id == 0u) return 0;
    rc = bh_gpio_internal_pin_state(slot->gpio_controller_id, pin, &state, &g_owner,
                                    NULL);
    if (rc) return rc;
    if (state == BH_GPIO_PIN_FAULTED) return -SYS_EIO;
    if (state == BH_GPIO_PIN_OWNED_GPIO) return -SYS_EBUSY;
    if (state == BH_GPIO_PIN_OWNED_ALT) {
        if (g_owner != owner) return -SYS_EBUSY;
        /* The same owner may switch its alternate function back to GPIO. */
    }
    return 0;
}

static int rollback_pin(pinctrl_slot_t *slot, uint32_t pin, pinctrl_pin_t *pstate) {
    bh_pinmux_config_t prev;
    int rc = 0;
    if (pstate->configured) {
        prev = pstate->applied;
    } else {
        prev = bh_pinmux_safe_default();
    }
    if (slot->ops->set_function) {
        rc = slot->ops->set_function(slot->ctx, pin, prev.function);
    }
    if (rc == 0 && slot->ops->apply_electrical) {
        rc = slot->ops->apply_electrical(slot->ctx, pin, &prev.electrical);
    }
    if (rc != 0) {
        pstate->faulted = true;
        if (slot->gpio_controller_id != 0u) {
            (void)bh_gpio_internal_mark_faulted(slot->gpio_controller_id, pin);
        }
        return -SYS_EIO;
    }
    return 0;
}

int bh_pinctrl_pin_configure(bh_pinctrl_id_t pinctrl_id, uint32_t pin,
                             bh_gpio_owner_t owner,
                             const bh_pinmux_config_t *config) {
    uint32_t c = 0u;
    int rc;
    if (!config || owner == 0u) return -SYS_EINVAL;
    rc = find_pinctrl(pinctrl_id, &c);
    if (rc) return rc;
    pinctrl_slot_t *slot = &g_pinctrl[c];
    if (pin >= slot->num_pins) return -SYS_EINVAL;
    if (config->function >= slot->num_functions) return -SYS_EINVAL;
    rc = check_electrical_caps(slot->capabilities, &config->electrical);
    if (rc) return rc;

    pinctrl_pin_t *pstate = &slot->pins[pin];
    if (pstate->faulted) return -SYS_EIO;
    bool want_alt = (config->function != BH_PINMUX_FUNCTION_GPIO);

    /* Ownership conflicts are checked before any backend call. */
    if (pstate->claimed && pstate->owner != owner) return -SYS_EBUSY;
    if (!want_alt && pstate->claimed) {
        /* Switching an owned alt-function claim back to GPIO is allowed only
         * by its owner; the claim is released after successful config. */
    }
    if (slot->gpio_controller_id != 0u) {
        rc = check_gpio_claim_conflict(slot, pin, owner);
        if (rc) return rc;
    }
    if (!want_alt && !pstate->claimed) {
        /* GPIO function: pin must be free in GPIO core (already checked). */
    }
    if (!slot->ops->apply_electrical && !electrical_default(&config->electrical)) {
        return -SYS_ENOSYS;
    }

    /* Reserve an alternate-function claim before touching the backend so a
     * failed configuration can always be rolled back cleanly. */
    if (want_alt && !pstate->claimed && slot->gpio_controller_id != 0u) {
        uint32_t gen = 0u;
        rc = bh_gpio_internal_claim_alt(slot->gpio_controller_id, pin, owner, &gen);
        if (rc) return rc;
        pstate->claim_generation = gen;
    }

    rc = slot->ops->set_function(slot->ctx, pin, config->function);
    if (rc == 0 && slot->ops->apply_electrical &&
        (!electrical_default(&config->electrical) || pstate->configured)) {
        rc = slot->ops->apply_electrical(slot->ctx, pin, &config->electrical);
    }
    if (rc != 0) {
        /* Roll back. If rollback fails, rollback_pin marks the pin faulted. */
        int rb = rollback_pin(slot, pin, pstate);
        if (want_alt && !pstate->claimed && slot->gpio_controller_id != 0u) {
            (void)bh_gpio_internal_release_alt(slot->gpio_controller_id, pin, owner);
        }
        if (rb != 0) return rb;
        return rc < 0 ? rc : -SYS_EIO;
    }

    /* Success: record shadow state and finalize ownership. */
    if (want_alt) {
        if (!pstate->claimed) {
            pstate->claimed = true;
            pstate->owner = owner;
            if (slot->gpio_controller_id == 0u) {
                pstate->claim_generation++;
                if (pstate->claim_generation == 0u) pstate->claim_generation = 1u;
            }
        }
    } else if (pstate->claimed) {
        if (slot->gpio_controller_id != 0u) {
            (void)bh_gpio_internal_release_alt(slot->gpio_controller_id, pin, pstate->owner);
        }
        pstate->claimed = false;
        pstate->owner = 0u;
        pstate->claim_generation = 0u;
    }
    pstate->applied.function = config->function;
    pstate->applied.electrical.pull = config->electrical.pull;
    pstate->applied.electrical.drive = config->electrical.drive;
    pstate->applied.electrical.open_drain = config->electrical.open_drain;
    pstate->applied.electrical.active_low = config->electrical.active_low;
    pstate->configured = true;
    return 0;
}

int bh_pinctrl_pin_release(bh_pinctrl_id_t pinctrl_id, uint32_t pin,
                           bh_gpio_owner_t owner) {
    uint32_t c = 0u;
    int rc = find_pinctrl(pinctrl_id, &c);
    if (rc) return rc;
    pinctrl_slot_t *slot = &g_pinctrl[c];
    if (pin >= slot->num_pins) return -SYS_EINVAL;
    pinctrl_pin_t *pstate = &slot->pins[pin];
    if (!pstate->claimed) return -SYS_ENOENT;
    if (pstate->owner != owner) return -SYS_EPERM;
    if (pstate->faulted) return -SYS_EIO;
    {
        bh_pinmux_config_t safe = bh_pinmux_safe_default();
        int f_rc = slot->ops->set_function(slot->ctx, pin, safe.function);
        int e_rc = 0;
        if (f_rc == 0 && slot->ops->apply_electrical) {
            e_rc = slot->ops->apply_electrical(slot->ctx, pin, &safe.electrical);
        }
        if (f_rc != 0 || e_rc != 0) {
            pstate->faulted = true;
            if (slot->gpio_controller_id != 0u) {
                (void)bh_gpio_internal_mark_faulted(slot->gpio_controller_id, pin);
            }
            return -SYS_EIO;
        }
    }
    if (slot->gpio_controller_id != 0u) {
        (void)bh_gpio_internal_release_alt(slot->gpio_controller_id, pin, owner);
    }
    reset_pin(pstate);
    return 0;
}

int bh_pinctrl_pin_get_config(bh_pinctrl_id_t pinctrl_id, uint32_t pin,
                              bh_pinmux_config_t *out_config) {
    uint32_t c = 0u;
    int rc = find_pinctrl(pinctrl_id, &c);
    if (rc) return rc;
    if (!out_config) return -SYS_EINVAL;
    if (pin >= g_pinctrl[c].num_pins) return -SYS_EINVAL;
    const pinctrl_pin_t *pstate = &g_pinctrl[c].pins[pin];
    if (!pstate->configured) return -SYS_ENOENT;
    out_config->function = pstate->applied.function;
    out_config->electrical.pull = pstate->applied.electrical.pull;
    out_config->electrical.drive = pstate->applied.electrical.drive;
    out_config->electrical.open_drain = pstate->applied.electrical.open_drain;
    out_config->electrical.active_low = pstate->applied.electrical.active_low;
    return 0;
}

int bh_pinctrl_pin_is_faulted(bh_pinctrl_id_t pinctrl_id, uint32_t pin,
                              bool *out_faulted) {
    uint32_t c = 0u;
    int rc = find_pinctrl(pinctrl_id, &c);
    if (rc) return rc;
    if (!out_faulted) return -SYS_EINVAL;
    if (pin >= g_pinctrl[c].num_pins) return -SYS_EINVAL;
    *out_faulted = g_pinctrl[c].pins[pin].faulted;
    return 0;
}

int bh_pinctrl_apply_table(bh_pinctrl_id_t pinctrl_id, bh_gpio_owner_t owner,
                           const bh_pinmux_entry_t *entries, uint32_t count) {
    uint32_t i;
    if (!entries && count > 0u) return -SYS_EINVAL;
    for (i = 0; i < count; i++) {
        int rc = bh_pinctrl_pin_configure(pinctrl_id, entries[i].pin, owner,
                                          &entries[i].config);
        if (rc) return rc;
    }
    return 0;
}
