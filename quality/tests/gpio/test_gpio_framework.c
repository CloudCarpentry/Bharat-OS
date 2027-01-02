/*
 * Host tests for BH-GPIO-P0-002A.
 * Deterministic production GPIO, ownership, pinctrl, events, debounce and
 * virtual controller tests. Uses only the public production interfaces.
 */
#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>

#include "../../../core/drivers/bus/gpio/gpio_core.h"
#include "../../../core/drivers/bus/gpio/gpio_event.h"
#include "../../../core/drivers/bus/gpio/gpio_debounce.h"
#include "../../../core/drivers/bus/gpio/gpio_virtual.h"
#include "../../../core/drivers/bus/gpio/pinctrl_core.h"
#include "bharat/uapi/sys_errno.h"

static int g_failures = 0;

#define CHECK(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        g_failures++; \
    } \
} while (0)

#define OWNER_A 0x1001u
#define OWNER_B 0x2002u
#define OWNER_C 0x3003u

static void reset_all(void) {
    (void)bh_gpio_core_reset();
    (void)bh_gpio_event_reset();
    (void)bh_gpio_debounce_reset_all();
    (void)bh_pinctrl_reset();
}

static int make_virtual(bh_gpio_virtual_t *v, uint32_t pins,
                        bh_gpio_controller_id_t *id) {
    bh_gpio_virtual_config_t cfg;
    cfg.num_pins = pins;
    cfg.capabilities = 0u;
    cfg.initial_input_mask = 0u;
    cfg.initial_output_mask = 0u;
    if (bh_gpio_virtual_init(v, &cfg) != 0) return -1;
    if (bh_gpio_virtual_register(v, id) != 0) return -1;
    return 0;
}

/* 1. Controller registration. */
static void test_controller_registration(void) {
    bh_gpio_virtual_t v;
    bh_gpio_controller_id_t id = 0u;
    bh_gpio_controller_info_t info;
    reset_all();
    CHECK(make_virtual(&v, 8u, &id) == 0);
    CHECK(id != 0u);
    CHECK(bh_gpio_controller_get_info(id, &info) == 0);
    CHECK(info.num_pins == 8u);
    CHECK(info.owned_pins == 0u);
    CHECK(info.controller_id == id);
    CHECK(info.capabilities & BH_GPIO_CAP_INPUT);
    CHECK(info.capabilities & BH_GPIO_CAP_OUTPUT);
    CHECK(bh_gpio_controller_unregister(id) == 0);
    CHECK(bh_gpio_controller_unregister(id) == -SYS_ENODEV);
}

/* 2. Multiple controllers with independent pin numbering. */
static void test_multiple_controllers(void) {
    bh_gpio_virtual_t v1;
    bh_gpio_virtual_t v2;
    bh_gpio_controller_id_t id1 = 0u;
    bh_gpio_controller_id_t id2 = 0u;
    bh_gpio_handle_t h1;
    bh_gpio_handle_t h2;
    uint32_t active = 0u;
    uint32_t capacity = 0u;
    reset_all();
    CHECK(make_virtual(&v1, 4u, &id1) == 0);
    CHECK(make_virtual(&v2, 6u, &id2) == 0);
    CHECK(id1 != id2);
    CHECK(bh_gpio_controller_count(&active, &capacity) == 0);
    CHECK(active == 2u);
    CHECK(capacity == BH_GPIO_MAX_CONTROLLERS);
    CHECK(bh_gpio_pin_acquire(id1, 0u, OWNER_A, NULL, &h1) == 0);
    CHECK(bh_gpio_pin_acquire(id2, 0u, OWNER_B, NULL, &h2) == 0);
    CHECK(h1.controller_id != h2.controller_id);
    CHECK(bh_gpio_pin_read(&h1, &(bool){false}) == 0);
    CHECK(bh_gpio_pin_release(&h1) == 0);
    CHECK(bh_gpio_pin_release(&h2) == 0);
}

/* 3. Invalid pin numbers and controller ids. */
static void test_invalid_pin(void) {
    bh_gpio_virtual_t v;
    bh_gpio_controller_id_t id = 0u;
    bh_gpio_handle_t h;
    bool avail = true;
    uint32_t calls;
    reset_all();
    CHECK(make_virtual(&v, 4u, &id) == 0);
    calls = v.backend_calls;
    CHECK(bh_gpio_pin_acquire(id, 4u, OWNER_A, NULL, &h) == -SYS_EINVAL);
    CHECK(bh_gpio_pin_acquire(id, 99u, OWNER_A, NULL, &h) == -SYS_EINVAL);
    CHECK(bh_gpio_pin_is_available(id, 4u, &avail) == -SYS_EINVAL);
    CHECK(bh_gpio_pin_acquire(0xFFFFFFFFu, 0u, OWNER_A, NULL, &h) == -SYS_ENODEV);
    CHECK(bh_gpio_pin_acquire(id, 0u, 0u, NULL, &h) == -SYS_EINVAL);
    CHECK(v.backend_calls == calls);
}

/* 4. Pin acquisition. */
static void test_pin_acquisition(void) {
    bh_gpio_virtual_t v;
    bh_gpio_controller_id_t id = 0u;
    bh_gpio_handle_t h;
    bool avail = true;
    bh_gpio_controller_info_t info;
    reset_all();
    CHECK(make_virtual(&v, 8u, &id) == 0);
    CHECK(bh_gpio_pin_is_available(id, 2u, &avail) == 0 && avail);
    CHECK(bh_gpio_pin_acquire(id, 2u, OWNER_A, NULL, &h) == 0);
    CHECK(h.owner == OWNER_A);
    CHECK(h.generation != 0u);
    CHECK(bh_gpio_pin_is_available(id, 2u, &avail) == 0 && !avail);
    CHECK(bh_gpio_controller_get_info(id, &info) == 0 && info.owned_pins == 1u);
    CHECK(bh_gpio_pin_release(&h) == 0);
}

/* 5. Duplicate pin acquisition rejection (before backend). */
static void test_duplicate_acquisition(void) {
    bh_gpio_virtual_t v;
    bh_gpio_controller_id_t id = 0u;
    bh_gpio_handle_t h1;
    bh_gpio_handle_t h2;
    uint32_t calls;
    reset_all();
    CHECK(make_virtual(&v, 4u, &id) == 0);
    CHECK(bh_gpio_pin_acquire(id, 1u, OWNER_A, NULL, &h1) == 0);
    calls = v.backend_calls;
    CHECK(bh_gpio_pin_acquire(id, 1u, OWNER_B, NULL, &h2) == -SYS_EBUSY);
    CHECK(bh_gpio_pin_acquire(id, 1u, OWNER_A, NULL, &h2) == -SYS_EBUSY);
    CHECK(v.backend_calls == calls);
    CHECK(bh_gpio_pin_release(&h1) == 0);
}

/* 6. Wrong-owner operation rejection (before backend). */
static void test_wrong_owner(void) {
    bh_gpio_virtual_t v;
    bh_gpio_controller_id_t id = 0u;
    bh_gpio_handle_t h;
    bh_gpio_handle_t forged;
    bool level = false;
    uint32_t calls;
    reset_all();
    CHECK(make_virtual(&v, 4u, &id) == 0);
    CHECK(bh_gpio_pin_acquire(id, 0u, OWNER_A, NULL, &h) == 0);
    forged.controller_id = h.controller_id;
    forged.pin = h.pin;
    forged.generation = h.generation;
    forged.owner = OWNER_B;
    calls = v.backend_calls;
    CHECK(bh_gpio_pin_read(&forged, &level) == -SYS_EPERM);
    CHECK(bh_gpio_pin_set_direction(&forged, BH_GPIO_DIR_OUTPUT) == -SYS_EPERM);
    CHECK(bh_gpio_pin_write(&forged, true) == -SYS_EPERM);
    CHECK(bh_gpio_pin_release(&forged) == -SYS_EPERM);
    CHECK(v.backend_calls == calls);
    CHECK(bh_gpio_pin_read(&h, &level) == 0);
    CHECK(bh_gpio_pin_release(&h) == 0);
}

/* 7. Pin release and reuse. */
static void test_release_and_reuse(void) {
    bh_gpio_virtual_t v;
    bh_gpio_controller_id_t id = 0u;
    bh_gpio_handle_t h1;
    bh_gpio_handle_t h2;
    bool avail = false;
    uint32_t gen1 = 0u;
    uint32_t gen2 = 0u;
    reset_all();
    CHECK(make_virtual(&v, 4u, &id) == 0);
    CHECK(bh_gpio_pin_acquire(id, 3u, OWNER_A, NULL, &h1) == 0);
    gen1 = h1.generation;
    CHECK(bh_gpio_pin_release(&h1) == 0);
    CHECK(h1.owner == 0u && h1.generation == 0u);
    CHECK(bh_gpio_pin_is_available(id, 3u, &avail) == 0 && avail);
    CHECK(bh_gpio_pin_acquire(id, 3u, OWNER_B, NULL, &h2) == 0);
    gen2 = h2.generation;
    CHECK(gen2 > gen1);
    CHECK(h2.owner == OWNER_B);
    CHECK(bh_gpio_pin_release(&h2) == 0);
}

/* 8. Stale handle rejection. */
static void test_stale_handle(void) {
    bh_gpio_virtual_t v;
    bh_gpio_controller_id_t id = 0u;
    bh_gpio_handle_t old_h;
    bh_gpio_handle_t new_h;
    bool level = false;
    bool valid = true;
    uint32_t calls;
    reset_all();
    CHECK(make_virtual(&v, 4u, &id) == 0);
    CHECK(bh_gpio_pin_acquire(id, 1u, OWNER_A, NULL, &old_h) == 0);
    bh_gpio_handle_t saved = old_h;
    CHECK(bh_gpio_pin_release(&old_h) == 0);
    CHECK(bh_gpio_pin_acquire(id, 1u, OWNER_B, NULL, &new_h) == 0);
    calls = v.backend_calls;
    CHECK(bh_gpio_pin_read(&saved, &level) == -SYS_ENOENT);
    CHECK(bh_gpio_pin_set_direction(&saved, BH_GPIO_DIR_OUTPUT) == -SYS_ENOENT);
    CHECK(bh_gpio_pin_release(&saved) == -SYS_ENOENT);
    CHECK(bh_gpio_pin_read(&old_h, &level) == -SYS_ENOENT);
    CHECK(bh_gpio_handle_is_valid(&saved, &valid) == 0 && !valid);
    CHECK(v.backend_calls == calls);
    CHECK(bh_gpio_pin_release(&new_h) == 0);
}

/* 9. Input reading. */
static void test_input_read(void) {
    bh_gpio_virtual_t v;
    bh_gpio_controller_id_t id = 0u;
    bh_gpio_handle_t h;
    bool level = false;
    reset_all();
    CHECK(make_virtual(&v, 4u, &id) == 0);
    CHECK(bh_gpio_pin_acquire(id, 0u, OWNER_A, NULL, &h) == 0);
    CHECK(bh_gpio_virtual_set_input_at(&v, 0u, true, 1u) == 0);
    CHECK(bh_gpio_pin_read(&h, &level) == 0 && level);
    CHECK(bh_gpio_virtual_set_input_at(&v, 0u, false, 2u) == 0);
    CHECK(bh_gpio_pin_read(&h, &level) == 0 && !level);
    CHECK(bh_gpio_pin_release(&h) == 0);
}

/* 10. Output writing and initial state. */
static void test_output_write(void) {
    bh_gpio_virtual_t v;
    bh_gpio_controller_id_t id = 0u;
    bh_gpio_handle_t h;
    bool raw = false;
    bh_gpio_dir_t dir = BH_GPIO_DIR_INPUT;
    reset_all();
    CHECK(make_virtual(&v, 4u, &id) == 0);
    CHECK(bh_gpio_pin_acquire(id, 1u, OWNER_A, NULL, &h) == 0);
    CHECK(bh_gpio_pin_init_output(&h, false) == 0);
    CHECK(bh_gpio_virtual_get_direction(&v, 1u, &dir) == 0 && dir == BH_GPIO_DIR_OUTPUT);
    CHECK(bh_gpio_virtual_get_output(&v, 1u, &raw) == 0 && !raw);
    CHECK(bh_gpio_pin_write(&h, true) == 0);
    CHECK(bh_gpio_virtual_get_output(&v, 1u, &raw) == 0 && raw);
    CHECK(bh_gpio_pin_write(&h, false) == 0);
    CHECK(bh_gpio_virtual_get_output(&v, 1u, &raw) == 0 && !raw);
    CHECK(bh_gpio_pin_release(&h) == 0);
}

/* 11. Invalid direction operation rejection. */
static void test_invalid_direction(void) {
    bh_gpio_virtual_t v;
    bh_gpio_controller_id_t id = 0u;
    bh_gpio_handle_t h;
    uint32_t calls;
    reset_all();
    CHECK(make_virtual(&v, 4u, &id) == 0);
    CHECK(bh_gpio_pin_acquire(id, 0u, OWNER_A, NULL, &h) == 0);
    calls = v.backend_calls;
    CHECK(bh_gpio_pin_write(&h, true) == -SYS_EPERM);
    CHECK(bh_gpio_pin_set_direction(&h, (bh_gpio_dir_t)7) == -SYS_EINVAL);
    CHECK(v.backend_calls == calls);
    CHECK(bh_gpio_pin_release(&h) == 0);
}

/* 12. Active-low interpretation. */
static void test_active_low(void) {
    bh_gpio_virtual_t v;
    bh_gpio_controller_id_t id = 0u;
    bh_gpio_handle_t h;
    bh_gpio_pin_config_t cfg;
    bool logical = false;
    bool raw = false;
    reset_all();
    CHECK(make_virtual(&v, 4u, &id) == 0);
    cfg.pull = BH_GPIO_PULL_NONE;
    cfg.drive = BH_GPIO_DRIVE_DEFAULT;
    cfg.open_drain = false;
    cfg.active_low = true;
    CHECK(bh_gpio_pin_acquire(id, 0u, OWNER_A, &cfg, &h) == 0);
    CHECK(bh_gpio_virtual_set_input_at(&v, 0u, true, 1u) == 0);
    CHECK(bh_gpio_pin_read(&h, &logical) == 0 && !logical);
    CHECK(bh_gpio_virtual_set_input_at(&v, 0u, false, 2u) == 0);
    CHECK(bh_gpio_pin_read(&h, &logical) == 0 && logical);
    CHECK(bh_gpio_pin_init_output(&h, true) == 0);
    CHECK(bh_gpio_virtual_get_output(&v, 0u, &raw) == 0 && !raw);
    CHECK(bh_gpio_pin_read(&h, &logical) == 0 && logical);
    CHECK(bh_gpio_pin_write(&h, false) == 0);
    CHECK(bh_gpio_virtual_get_output(&v, 0u, &raw) == 0 && raw);
    CHECK(bh_gpio_pin_release(&h) == 0);
}

/* 13. Unsupported electrical configuration (before backend). */
static void test_unsupported_electrical(void) {
    bh_gpio_virtual_t v;
    bh_gpio_virtual_config_t vcfg;
    bh_gpio_controller_id_t id = 0u;
    bh_gpio_handle_t h;
    bh_gpio_pin_config_t cfg;
    uint32_t calls;
    reset_all();
    vcfg.num_pins = 4u;
    vcfg.capabilities = BH_GPIO_CAP_INPUT | BH_GPIO_CAP_OUTPUT;
    vcfg.initial_input_mask = 0u;
    vcfg.initial_output_mask = 0u;
    CHECK(bh_gpio_virtual_init(&v, &vcfg) == 0);
    CHECK(bh_gpio_virtual_register(&v, &id) == 0);
    calls = v.backend_calls;
    cfg.pull = BH_GPIO_PULL_UP;
    cfg.drive = BH_GPIO_DRIVE_DEFAULT;
    cfg.open_drain = false;
    cfg.active_low = false;
    CHECK(bh_gpio_pin_acquire(id, 0u, OWNER_A, &cfg, &h) == -SYS_ENOSYS);
    cfg.pull = BH_GPIO_PULL_NONE;
    cfg.open_drain = true;
    CHECK(bh_gpio_pin_acquire(id, 0u, OWNER_A, &cfg, &h) == -SYS_ENOSYS);
    cfg.open_drain = false;
    cfg.drive = BH_GPIO_DRIVE_HIGH;
    CHECK(bh_gpio_pin_acquire(id, 0u, OWNER_A, &cfg, &h) == -SYS_ENOSYS);
    CHECK(v.backend_calls == calls);
    CHECK(bh_gpio_pin_acquire(id, 0u, OWNER_A, NULL, &h) == 0);
    cfg.pull = BH_GPIO_PULL_DOWN;
    CHECK(bh_gpio_pin_set_config(&h, &cfg) == -SYS_ENOSYS);
    CHECK(v.backend_calls == calls + 1u); /* acquire input direction */
    CHECK(bh_gpio_pin_release(&h) == 0);
}

/* 14. Pin multiplexing conflicts between GPIO and alternate functions. */
static void test_pinmux_conflict(void) {
    bh_gpio_virtual_t v;
    bh_gpio_controller_id_t id = 0u;
    bh_pinctrl_desc_t pdesc;
    bh_pinctrl_id_t pid = 0u;
    bh_pinmux_config_t alt = bh_pinmux_safe_default();
    bh_gpio_handle_t h;
    reset_all();
    CHECK(make_virtual(&v, 8u, &id) == 0);
    pdesc.name = "virtual-pinctrl";
    pdesc.ctx = &v;
    pdesc.ops = &bh_gpio_virtual_pinctrl_ops;
    pdesc.num_pins = 8u;
    pdesc.num_functions = 4u;
    pdesc.capabilities = 0u;
    pdesc.gpio_controller_id = id;
    CHECK(bh_pinctrl_controller_register(&pdesc, &pid) == 0);
    alt.function = 1u;
    CHECK(bh_pinctrl_pin_configure(pid, 0u, OWNER_A, &alt) == 0);
    CHECK(bh_gpio_pin_acquire(id, 0u, OWNER_B, NULL, &h) == -SYS_EBUSY);
    CHECK(bh_gpio_pin_acquire(id, 1u, OWNER_B, NULL, &h) == 0);
    CHECK(bh_pinctrl_pin_configure(pid, 1u, OWNER_A, &alt) == -SYS_EBUSY);
    /* Another alternate owner is rejected. */
    CHECK(bh_pinctrl_pin_configure(pid, 0u, OWNER_C, &alt) == -SYS_EBUSY);
    /* Same owner can switch the pin back to GPIO and release the claim. */
    alt.function = 0u;
    CHECK(bh_pinctrl_pin_configure(pid, 0u, OWNER_A, &alt) == 0);
    CHECK(bh_gpio_pin_acquire(id, 0u, OWNER_B, NULL, &(bh_gpio_handle_t){0}) == 0);
    CHECK(bh_gpio_pin_release(&h) == 0);
    alt.function = 2u;
    CHECK(bh_pinctrl_pin_configure(pid, 5u, OWNER_A, &alt) == 0);
    CHECK(bh_pinctrl_pin_release(pid, 5u, OWNER_B) == -SYS_EPERM);
    CHECK(bh_pinctrl_pin_release(pid, 5u, OWNER_A) == 0);
}

/* 15. Backend configuration failure, rollback and fault marking. */
static void test_backend_config_failure(void) {
    bh_gpio_virtual_t v;
    bh_gpio_controller_id_t id = 0u;
    bh_pinctrl_desc_t pdesc;
    bh_pinctrl_id_t pid = 0u;
    bh_gpio_handle_t h;
    bh_gpio_pin_config_t cfg;
    bh_pinmux_config_t mux = bh_pinmux_safe_default();
    bool faulted = false;
    bool avail = false;
    reset_all();
    CHECK(make_virtual(&v, 8u, &id) == 0);
    cfg.pull = BH_GPIO_PULL_UP;
    cfg.drive = BH_GPIO_DRIVE_DEFAULT;
    cfg.open_drain = false;
    cfg.active_low = false;
    v.fail_electrical_once_mask = 1u << 2;
    CHECK(bh_gpio_pin_acquire(id, 2u, OWNER_A, &cfg, &h) == -SYS_EIO);
    CHECK(bh_gpio_pin_is_available(id, 2u, &avail) == 0 && avail);
    CHECK(bh_gpio_pin_acquire(id, 2u, OWNER_A, &cfg, &h) == 0);
    CHECK(bh_gpio_pin_release(&h) == 0);
    v.unsupported_electrical_mask = 1u << 4;
    CHECK(bh_gpio_pin_acquire(id, 4u, OWNER_A, &cfg, &h) == -SYS_ENOSYS);
    v.unsupported_electrical_mask = 0u;

    pdesc.name = "virtual-pinctrl";
    pdesc.ctx = &v;
    pdesc.ops = &bh_gpio_virtual_pinctrl_ops;
    pdesc.num_pins = 8u;
    pdesc.num_functions = 4u;
    pdesc.capabilities = BH_GPIO_CAP_PULL_UP | BH_GPIO_CAP_PULL_DOWN |
                        BH_GPIO_CAP_HIZ | BH_GPIO_CAP_OPEN_DRAIN |
                        BH_GPIO_CAP_DRIVE_STRENGTH | BH_GPIO_CAP_INPUT |
                        BH_GPIO_CAP_OUTPUT;
    pdesc.gpio_controller_id = id;
    CHECK(bh_pinctrl_controller_register(&pdesc, &pid) == 0);

    /* One-shot electrical failure: rollback returns the pin to safe default. */
    mux.function = 1u;
    mux.electrical.pull = BH_GPIO_PULL_UP;
    v.fail_pinctrl_electrical_once_mask = 1u << 3;
    CHECK(bh_pinctrl_pin_configure(pid, 3u, OWNER_A, &mux) == -SYS_EIO);
    CHECK(bh_pinctrl_pin_is_faulted(pid, 3u, &faulted) == 0 && !faulted);
    CHECK((v.pull_up_mask & (1u << 3)) == 0u);
    CHECK(v.pinctrl_functions[3] == 0u);
    CHECK(bh_gpio_pin_is_available(id, 3u, &avail) == 0 && avail);
    CHECK(bh_pinctrl_pin_configure(pid, 3u, OWNER_A, &mux) == 0);

    /* Rollback itself fails: pin is marked faulted and cannot be reused. */
    v.pinctrl_rollback_fail = true;
    CHECK(bh_pinctrl_pin_configure(pid, 4u, OWNER_A, &mux) == -SYS_EIO);
    CHECK(bh_pinctrl_pin_is_faulted(pid, 4u, &faulted) == 0 && faulted);
    CHECK(bh_pinctrl_pin_configure(pid, 4u, OWNER_A, &mux) == -SYS_EIO);
}

/* 16-18, level. Rising, falling, both-edge and level event delivery. */
static void test_edges(void) {
    bh_gpio_virtual_t v;
    bh_gpio_controller_id_t id = 0u;
    bh_gpio_handle_t h;
    bh_gpio_subscription_desc_t sdesc;
    bh_gpio_event_t ev;
    uint32_t sub = 0u;
    reset_all();
    CHECK(make_virtual(&v, 4u, &id) == 0);
    CHECK(bh_gpio_pin_acquire(id, 0u, OWNER_A, NULL, &h) == 0);
    CHECK(bh_gpio_pin_set_irq(&h, BH_GPIO_TRIGGER_RISING | BH_GPIO_TRIGGER_FALLING, true) == 0);
    sdesc.handle = h;
    sdesc.triggers = BH_GPIO_TRIGGER_RISING | BH_GPIO_TRIGGER_FALLING;
    sdesc.coalesce = false;
    CHECK(bh_gpio_event_subscribe(&sdesc, &sub) == 0);
    CHECK(bh_gpio_event_poll(sub, &ev) == -SYS_EAGAIN);
    CHECK(bh_gpio_virtual_set_input_at(&v, 0u, true, 10u) == 0);
    CHECK(bh_gpio_event_poll(sub, &ev) == 0);
    CHECK(ev.kind == BH_GPIO_TRIGGER_RISING);
    CHECK(ev.timestamp == 10u);
    CHECK(ev.pin == 0u && ev.pin_generation == h.generation);
    CHECK(bh_gpio_event_poll(sub, &ev) == -SYS_EAGAIN);
    CHECK(bh_gpio_virtual_set_input_at(&v, 0u, false, 20u) == 0);
    CHECK(bh_gpio_event_poll(sub, &ev) == 0);
    CHECK(ev.kind == BH_GPIO_TRIGGER_FALLING);
    CHECK(ev.timestamp == 20u);
    /* Rising-only subscription ignores falling edges. */
    CHECK(bh_gpio_event_unsubscribe(sub) == 0);
    sdesc.triggers = BH_GPIO_TRIGGER_RISING;
    CHECK(bh_gpio_event_subscribe(&sdesc, &sub) == 0);
    CHECK(bh_gpio_virtual_set_input_at(&v, 0u, true, 30u) == 0);
    CHECK(bh_gpio_virtual_set_input_at(&v, 0u, false, 31u) == 0);
    CHECK(bh_gpio_event_poll(sub, &ev) == 0);
    CHECK(ev.kind == BH_GPIO_TRIGGER_RISING && ev.timestamp == 30u);
    CHECK(bh_gpio_event_poll(sub, &ev) == -SYS_EAGAIN);
    CHECK(bh_gpio_event_unsubscribe(sub) == 0);
    /* Level-triggered event where supported. */
    CHECK(bh_gpio_pin_set_irq(&h, BH_GPIO_TRIGGER_LEVEL_HIGH, true) == 0);
    sdesc.triggers = BH_GPIO_TRIGGER_LEVEL_HIGH;
    CHECK(bh_gpio_event_subscribe(&sdesc, &sub) == 0);
    CHECK(bh_gpio_virtual_set_input_at(&v, 0u, true, 40u) == 0);
    CHECK(bh_gpio_event_poll(sub, &ev) == 0);
    CHECK(ev.kind == BH_GPIO_TRIGGER_LEVEL_HIGH && ev.timestamp == 40u);
    CHECK(bh_gpio_event_unsubscribe(sub) == 0);
    CHECK(bh_gpio_pin_release(&h) == 0);
}

/* 19. Event queue overflow and dropped-event accounting. */
static void test_queue_overflow(void) {
    bh_gpio_virtual_t v;
    bh_gpio_controller_id_t id = 0u;
    bh_gpio_handle_t h;
    bh_gpio_subscription_desc_t sdesc;
    bh_gpio_event_stats_t stats;
    bh_gpio_event_t ev;
    uint32_t sub = 0u;
    uint32_t i;
    reset_all();
    CHECK(make_virtual(&v, 4u, &id) == 0);
    CHECK(bh_gpio_pin_acquire(id, 0u, OWNER_A, NULL, &h) == 0);
    CHECK(bh_gpio_pin_set_irq(&h, BH_GPIO_TRIGGER_RISING, true) == 0);
    sdesc.handle = h;
    sdesc.triggers = BH_GPIO_TRIGGER_RISING;
    sdesc.coalesce = false;
    CHECK(bh_gpio_event_subscribe(&sdesc, &sub) == 0);
    CHECK(bh_gpio_virtual_irq_burst(&v, 0u, BH_GPIO_TRIGGER_RISING,
                                    BH_GPIO_EVENT_QUEUE_DEPTH + 5u, 1u, 100u) == 0);
    CHECK(bh_gpio_event_get_stats(sub, &stats) == 0);
    CHECK(stats.pending == BH_GPIO_EVENT_QUEUE_DEPTH);
    CHECK(stats.dropped == 5u);
    CHECK(stats.queue_capacity == BH_GPIO_EVENT_QUEUE_DEPTH);
    for (i = 0; i < BH_GPIO_EVENT_QUEUE_DEPTH; i++) {
        CHECK(bh_gpio_event_poll(sub, &ev) == 0);
    }
    CHECK(bh_gpio_event_get_stats(sub, &stats) == 0);
    CHECK(stats.delivered == BH_GPIO_EVENT_QUEUE_DEPTH);
    CHECK(bh_gpio_event_unsubscribe(sub) == 0);
    /* Coalescing collapses adjacent duplicate events. */
    sdesc.coalesce = true;
    CHECK(bh_gpio_event_subscribe(&sdesc, &sub) == 0);
    CHECK(bh_gpio_virtual_irq_burst(&v, 0u, BH_GPIO_TRIGGER_RISING, 5u, 1u, 200u) == 0);
    CHECK(bh_gpio_event_get_stats(sub, &stats) == 0);
    CHECK(stats.pending == 1u && stats.coalesced == 4u && stats.dropped == 0u);
    CHECK(bh_gpio_event_poll(sub, &ev) == 0 && ev.timestamp == 204u);
    CHECK(bh_gpio_event_unsubscribe(sub) == 0);
    CHECK(bh_gpio_pin_release(&h) == 0);
}

/* 20. Event subscription cancellation. */
static void test_cancel_subscription(void) {
    bh_gpio_virtual_t v;
    bh_gpio_controller_id_t id = 0u;
    bh_gpio_handle_t h;
    bh_gpio_subscription_desc_t sdesc;
    bh_gpio_event_t ev;
    uint32_t sub = 0u;
    bool active = true;
    reset_all();
    CHECK(make_virtual(&v, 4u, &id) == 0);
    CHECK(bh_gpio_pin_acquire(id, 0u, OWNER_A, NULL, &h) == 0);
    sdesc.handle = h;
    sdesc.triggers = BH_GPIO_TRIGGER_RISING;
    sdesc.coalesce = false;
    CHECK(bh_gpio_event_subscribe(&sdesc, &sub) == 0);
    CHECK(bh_gpio_event_unsubscribe(sub) == 0);
    CHECK(bh_gpio_event_poll(sub, &ev) == -SYS_ENOENT);
    CHECK(bh_gpio_event_subscription_active(sub, &active) == 0 && !active);
    CHECK(bh_gpio_event_unsubscribe(sub) == -SYS_ENOENT);
    CHECK(bh_gpio_pin_release(&h) == 0);
}

/* 21-22. Button bounce suppression and valid transition after debounce. */
static void test_debounce_bounce(void) {
    bh_gpio_virtual_t v;
    bh_gpio_controller_id_t id = 0u;
    bh_gpio_handle_t h;
    bool stable = false;
    bool changed = false;
    reset_all();
    CHECK(make_virtual(&v, 4u, &id) == 0);
    CHECK(bh_gpio_pin_acquire(id, 0u, OWNER_A, NULL, &h) == 0);
    CHECK(bh_gpio_debounce_configure(id, 0u, 20u, true) == 0);
    CHECK(bh_gpio_debounce_reset(id, 0u, false) == 0);
    /* Rapid transitions: never report stable before the full interval. */
    CHECK(bh_gpio_debounce_feed(id, 0u, true, 10u, &stable, &changed) == 0);
    CHECK(!changed && !stable);
    CHECK(bh_gpio_debounce_feed(id, 0u, false, 12u, &stable, &changed) == 0);
    CHECK(!changed && !stable);
    CHECK(bh_gpio_debounce_feed(id, 0u, true, 14u, &stable, &changed) == 0);
    CHECK(!changed && !stable);
    CHECK(bh_gpio_debounce_feed(id, 0u, true, 33u, &stable, &changed) == 0);
    CHECK(!changed && !stable);
    CHECK(bh_gpio_debounce_feed(id, 0u, true, 34u, &stable, &changed) == 0);
    CHECK(changed && stable);
    /* Debounce window not yet elapsed: a new candidate waits the full run. */
    CHECK(bh_gpio_debounce_feed(id, 0u, false, 50u, &stable, &changed) == 0);
    CHECK(!changed && stable);
    CHECK(bh_gpio_debounce_feed(id, 0u, false, 69u, &stable, &changed) == 0);
    CHECK(!changed && stable);
    CHECK(bh_gpio_debounce_feed(id, 0u, false, 70u, &stable, &changed) == 0);
    CHECK(changed && !stable);
    /* Disabled debounce accepts the level immediately. */
    CHECK(bh_gpio_debounce_configure(id, 0u, 20u, false) == 0);
    CHECK(bh_gpio_debounce_feed(id, 0u, true, 71u, &stable, &changed) == 0);
    CHECK(changed && stable);
    CHECK(bh_gpio_pin_release(&h) == 0);
}

/* 23. Independent debounce state across pins. */
static void test_debounce_independent(void) {
    bh_gpio_virtual_t v;
    bh_gpio_controller_id_t id = 0u;
    bh_gpio_handle_t h0;
    bh_gpio_handle_t h1;
    bool stable0 = false;
    bool stable1 = false;
    bool changed0 = false;
    bool changed1 = false;
    reset_all();
    CHECK(make_virtual(&v, 4u, &id) == 0);
    CHECK(bh_gpio_pin_acquire(id, 0u, OWNER_A, NULL, &h0) == 0);
    CHECK(bh_gpio_pin_acquire(id, 1u, OWNER_A, NULL, &h1) == 0);
    CHECK(bh_gpio_debounce_configure(id, 0u, 10u, true) == 0);
    CHECK(bh_gpio_debounce_configure(id, 1u, 50u, true) == 0);
    CHECK(bh_gpio_debounce_reset(id, 0u, false) == 0);
    CHECK(bh_gpio_debounce_reset(id, 1u, false) == 0);
    /* Poll reads the backend level and feeds it; both pins start low. */
    CHECK(bh_gpio_virtual_set_input_at(&v, 0u, true, 0u) == 0);
    CHECK(bh_gpio_virtual_set_input_at(&v, 1u, true, 0u) == 0);
    CHECK(bh_gpio_debounce_poll(&h0, 10u, &stable0, &changed0) == 0);
    CHECK(!changed0 && !stable0);
    CHECK(bh_gpio_debounce_poll(&h1, 10u, &stable1, &changed1) == 0);
    CHECK(!changed1 && !stable1);
    CHECK(bh_gpio_debounce_poll(&h0, 19u, &stable0, &changed0) == 0);
    CHECK(!changed0 && !stable0);
    CHECK(bh_gpio_debounce_poll(&h0, 20u, &stable0, &changed0) == 0);
    CHECK(changed0 && stable0);
    CHECK(bh_gpio_debounce_poll(&h1, 59u, &stable1, &changed1) == 0);
    CHECK(!changed1 && !stable1);
    CHECK(bh_gpio_debounce_poll(&h1, 60u, &stable1, &changed1) == 0);
    CHECK(changed1 && stable1);
    CHECK(bh_gpio_pin_release(&h0) == 0);
    CHECK(bh_gpio_pin_release(&h1) == 0);
}

/* 24. Timer wraparound safety. */
static void test_debounce_wraparound(void) {
    bh_gpio_virtual_t v;
    bh_gpio_controller_id_t id = 0u;
    bh_gpio_handle_t h;
    bool stable = false;
    bool changed = false;
    reset_all();
    CHECK(make_virtual(&v, 4u, &id) == 0);
    CHECK(bh_gpio_pin_acquire(id, 0u, OWNER_A, NULL, &h) == 0);
    CHECK(bh_gpio_debounce_configure(id, 0u, 40u, true) == 0);
    CHECK(bh_gpio_debounce_reset(id, 0u, false) == 0);
    CHECK(bh_gpio_debounce_feed(id, 0u, true, 0xFFFFFFE0u, &stable, &changed) == 0);
    CHECK(!changed && !stable);
    CHECK(bh_gpio_debounce_feed(id, 0u, true, 0x00000000u, &stable, &changed) == 0);
    CHECK(!changed && !stable); /* elapsed = 32 < 40 */
    CHECK(bh_gpio_debounce_feed(id, 0u, true, 0x00000007u, &stable, &changed) == 0);
    CHECK(!changed && !stable);  /* elapsed = 39 < 40 */
    CHECK(bh_gpio_debounce_feed(id, 0u, true, 0x00000008u, &stable, &changed) == 0);
    CHECK(changed && stable);    /* elapsed = 40 */
    /* Restart interval near wrap for the opposite edge. */
    CHECK(bh_gpio_debounce_feed(id, 0u, false, 0xFFFFFFF8u, &stable, &changed) == 0);
    CHECK(!changed && stable);
    CHECK(bh_gpio_debounce_feed(id, 0u, false, 0x0000001Fu, &stable, &changed) == 0);
    CHECK(!changed && stable);   /* elapsed = 39 < 40 */
    CHECK(bh_gpio_debounce_feed(id, 0u, false, 0x00000020u, &stable, &changed) == 0);
    CHECK(changed && !stable);   /* elapsed = 40 */
    CHECK(bh_gpio_pin_release(&h) == 0);
}

/* 25. Controller removal with active subscriptions. */
static void test_controller_removal(void) {
    bh_gpio_virtual_t v;
    bh_gpio_controller_id_t id = 0u;
    bh_gpio_handle_t h;
    bh_gpio_subscription_desc_t sdesc;
    bh_gpio_event_t ev;
    uint32_t sub = 0u;
    bool active = true;
    reset_all();
    CHECK(make_virtual(&v, 4u, &id) == 0);
    CHECK(bh_gpio_pin_acquire(id, 0u, OWNER_A, NULL, &h) == 0);
    CHECK(bh_gpio_pin_set_irq(&h, BH_GPIO_TRIGGER_RISING, true) == 0);
    sdesc.handle = h;
    sdesc.triggers = BH_GPIO_TRIGGER_RISING;
    sdesc.coalesce = false;
    CHECK(bh_gpio_event_subscribe(&sdesc, &sub) == 0);
    CHECK(bh_gpio_virtual_set_input_at(&v, 0u, true, 5u) == 0);
    CHECK(bh_gpio_virtual_unregister(&v) == 0);
    CHECK(bh_gpio_event_subscription_active(sub, &active) == 0 && !active);
    CHECK(bh_gpio_event_poll(sub, &ev) == -SYS_ENOENT);
    CHECK(bh_gpio_event_subscription_active(sub, &active) != 0 || !active);
    CHECK(bh_gpio_pin_release(&h) == -SYS_ENODEV);
}

/* 26. Stale events following pin release. */
static void test_stale_events_after_release(void) {
    bh_gpio_virtual_t v;
    bh_gpio_controller_id_t id = 0u;
    bh_gpio_handle_t h;
    bh_gpio_handle_t h2;
    bh_gpio_subscription_desc_t sdesc;
    bh_gpio_event_t ev;
    uint32_t sub = 0u;
    reset_all();
    CHECK(make_virtual(&v, 4u, &id) == 0);
    CHECK(bh_gpio_pin_acquire(id, 0u, OWNER_A, NULL, &h) == 0);
    CHECK(bh_gpio_pin_set_irq(&h, BH_GPIO_TRIGGER_RISING, true) == 0);
    sdesc.handle = h;
    sdesc.triggers = BH_GPIO_TRIGGER_RISING;
    sdesc.coalesce = false;
    CHECK(bh_gpio_event_subscribe(&sdesc, &sub) == 0);
    CHECK(bh_gpio_virtual_set_input_at(&v, 0u, true, 5u) == 0);
    CHECK(bh_gpio_pin_release(&h) == 0);
    CHECK(bh_gpio_event_poll(sub, &ev) == -SYS_ENOENT);
    /* Reacquire the same pin: the old handle cannot publish stale events. */
    CHECK(bh_gpio_pin_acquire(id, 0u, OWNER_B, NULL, &h2) == 0);
    CHECK(bh_gpio_event_publish(&h, BH_GPIO_TRIGGER_RISING, 6u) == -SYS_ENOENT);
    CHECK(bh_gpio_pin_release(&h2) == 0);
}

/* 27. Repeated acquire/release and event stress (>= 100,000 operations). */
static void test_stress(void) {
    bh_gpio_virtual_t v1;
    bh_gpio_virtual_t v2;
    bh_gpio_controller_id_t id1 = 0u;
    bh_gpio_controller_id_t id2 = 0u;
    bh_gpio_handle_t h;
    bh_gpio_handle_t hsub;
    bh_gpio_subscription_desc_t sdesc;
    bh_gpio_event_t ev;
    bh_gpio_event_stats_t stats;
    uint32_t sub = 0u;
    uint32_t i;
    uint32_t iterations = 100000u;
    reset_all();
    CHECK(make_virtual(&v1, 8u, &id1) == 0);
    CHECK(make_virtual(&v2, 8u, &id2) == 0);
    CHECK(bh_gpio_pin_acquire(id1, 7u, OWNER_A, NULL, &hsub) == 0);
    CHECK(bh_gpio_pin_set_irq(&hsub, BH_GPIO_TRIGGER_RISING, true) == 0);
    sdesc.handle = hsub;
    sdesc.triggers = BH_GPIO_TRIGGER_RISING;
    sdesc.coalesce = true;
    CHECK(bh_gpio_event_subscribe(&sdesc, &sub) == 0);
    for (i = 0; i < iterations; i++) {
        bh_gpio_controller_id_t cid = (i & 1u) ? id2 : id1;
        uint32_t pin = i % 4u;
        uint32_t gen = 0u;
        CHECK(bh_gpio_pin_acquire(cid, pin, OWNER_A + (i & 7u), NULL, &h) == 0);
        CHECK(bh_gpio_pin_get_generation(cid, pin, &gen) == 0);
        CHECK(gen != 0u);
        (void)bh_gpio_pin_read(&h, &(bool){false});
        CHECK(bh_gpio_pin_release(&h) == 0);
        CHECK(bh_gpio_event_publish(&h, BH_GPIO_TRIGGER_RISING, i) == -SYS_ENOENT);
    }
    /* Release the subscribed pin: the subscription becomes stale safely. */
    CHECK(bh_gpio_pin_release(&hsub) == 0);
    {
        bool active = true;
        CHECK(bh_gpio_event_subscription_active(sub, &active) == 0 && !active);
    }
    CHECK(bh_gpio_pin_acquire(id1, 7u, OWNER_A, NULL, &hsub) == 0);
    CHECK(bh_gpio_pin_set_irq(&hsub, BH_GPIO_TRIGGER_RISING, true) == 0);
    sdesc.handle = hsub;
    CHECK(bh_gpio_event_subscribe(&sdesc, &sub) == 0);
    for (i = 0; i < iterations; i++) {
        CHECK(bh_gpio_virtual_set_input_at(&v1, 7u, true, i * 2u + 1u) == 0);
        CHECK(bh_gpio_virtual_set_input_at(&v1, 7u, false, i * 2u + 2u) == 0);
        CHECK(bh_gpio_event_poll(sub, &ev) == 0);
        CHECK(ev.kind == BH_GPIO_TRIGGER_RISING);
    }
    CHECK(bh_gpio_event_get_stats(sub, &stats) == 0);
    CHECK(stats.delivered == iterations);
    CHECK(stats.dropped == 0u);
    CHECK(bh_gpio_pin_release(&hsub) == 0);
}

/* 28. Build-time capacity boundaries. */
static void test_capacity_boundaries(void) {
    bh_gpio_virtual_t vs[BH_GPIO_MAX_CONTROLLERS];
    bh_gpio_controller_id_t ids[BH_GPIO_MAX_CONTROLLERS];
    bh_gpio_virtual_t extra;
    bh_gpio_controller_id_t extra_id = 0u;
    bh_gpio_virtual_config_t cfg;
    bh_gpio_handle_t h;
    bh_gpio_subscription_desc_t sdesc;
    bh_gpio_event_t ev;
    uint32_t subs[BH_GPIO_MAX_SUBSCRIPTIONS];
    uint32_t i;
    reset_all();
    cfg.num_pins = BH_GPIO_MAX_PINS_PER_CONTROLLER + 1u;
    cfg.capabilities = 0u;
    cfg.initial_input_mask = 0u;
    cfg.initial_output_mask = 0u;
    CHECK(bh_gpio_virtual_init(&extra, &cfg) == -SYS_EINVAL);
    cfg.num_pins = 0u;
    CHECK(bh_gpio_virtual_init(&extra, &cfg) == -SYS_EINVAL);

    cfg.num_pins = 4u;
    for (i = 0; i < BH_GPIO_MAX_CONTROLLERS; i++) {
        CHECK(bh_gpio_virtual_init(&vs[i], &cfg) == 0);
        CHECK(bh_gpio_virtual_register(&vs[i], &ids[i]) == 0);
    }
    CHECK(bh_gpio_virtual_init(&extra, &cfg) == 0);
    CHECK(bh_gpio_virtual_register(&extra, &extra_id) == -SYS_ENOSPC);

    CHECK(bh_gpio_pin_acquire(ids[0], 0u, OWNER_A, NULL, &h) == 0);
    sdesc.handle = h;
    sdesc.triggers = BH_GPIO_TRIGGER_RISING;
    sdesc.coalesce = false;
    for (i = 0; i < BH_GPIO_MAX_SUBSCRIPTIONS; i++) {
        CHECK(bh_gpio_event_subscribe(&sdesc, &subs[i]) == 0);
    }
    CHECK(bh_gpio_event_subscribe(&sdesc, &i) == -SYS_ENOSPC);
    CHECK(bh_gpio_event_unsubscribe(subs[0]) == 0);
    CHECK(bh_gpio_event_subscribe(&sdesc, &subs[0]) == 0);
    for (i = 0; i < BH_GPIO_MAX_SUBSCRIPTIONS; i++) {
        CHECK(bh_gpio_event_unsubscribe(subs[i]) == 0);
    }
    CHECK(bh_gpio_event_poll(subs[0], &ev) == -SYS_ENOENT);
    CHECK(bh_gpio_pin_release(&h) == 0);
}

/* Footprint report (not a pass/fail test; prints static memory figures). */
static void print_footprint(void) {
    uint32_t core_total = 0u;
    uint32_t per_ctrl = 0u;
    uint32_t per_pin = 0u;
    uint32_t ev_total = 0u;
    uint32_t per_queue = 0u;
    CHECK(bh_gpio_core_get_footprint(&core_total, &per_ctrl, &per_pin) == 0);
    CHECK(bh_gpio_event_get_footprint(&ev_total, &per_queue) == 0);
    printf("GPIO footprint (default config):\n");
    printf("  controllers: max=%u, slot=%u bytes\n",
           (unsigned)BH_GPIO_MAX_CONTROLLERS, (unsigned)per_ctrl);
    printf("  pins: max_per_controller=%u, record=%u bytes\n",
           (unsigned)BH_GPIO_MAX_PINS_PER_CONTROLLER, (unsigned)per_pin);
    printf("  gpio core static total: %u bytes\n", (unsigned)core_total);
    printf("  event subscriptions: max=%u, queue depth=%u, per_queue=%u bytes, total=%u bytes\n",
           (unsigned)BH_GPIO_MAX_SUBSCRIPTIONS,
           (unsigned)BH_GPIO_EVENT_QUEUE_DEPTH,
           (unsigned)per_queue, (unsigned)ev_total);
    printf("  debounce static total: %u bytes\n",
           (unsigned)bh_gpio_debounce_footprint());
    printf("  pinctrl static total: %u bytes\n",
           (unsigned)bh_pinctrl_footprint());
    printf("  virtual controller struct: %u bytes\n",
           (unsigned)sizeof(bh_gpio_virtual_t));
}

int main(void) {
    test_controller_registration();
    test_multiple_controllers();
    test_invalid_pin();
    test_pin_acquisition();
    test_duplicate_acquisition();
    test_wrong_owner();
    test_release_and_reuse();
    test_stale_handle();
    test_input_read();
    test_output_write();
    test_invalid_direction();
    test_active_low();
    test_unsupported_electrical();
    test_pinmux_conflict();
    test_backend_config_failure();
    test_edges();
    test_queue_overflow();
    test_cancel_subscription();
    test_debounce_bounce();
    test_debounce_independent();
    test_debounce_wraparound();
    test_controller_removal();
    test_stale_events_after_release();
    test_stress();
    test_capacity_boundaries();
    print_footprint();
    if (g_failures != 0) {
        fprintf(stderr, "GPIO framework tests FAILED: %d failure(s)\n", g_failures);
        return 1;
    }
    printf("GPIO framework tests PASSED\n");
    return 0;
}
