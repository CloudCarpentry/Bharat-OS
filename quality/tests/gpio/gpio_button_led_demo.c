/*
 * Host demonstration: virtual push button -> debounce -> GPIO event -> LED.
 * Exercises the production GPIO, event, debounce and pinctrl interfaces.
 */
#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>

#include "../../../core/drivers/bus/gpio/gpio_core.h"
#include "../../../core/drivers/bus/gpio/gpio_event.h"
#include "../../../core/drivers/bus/gpio/gpio_debounce.h"
#include "../../../core/drivers/bus/gpio/gpio_virtual.h"
#include "../../../core/drivers/bus/gpio/pinctrl_core.h"

#define OWNER_BUTTON 0xB0770u
#define OWNER_LED    0x1ED00u

int main(void) {
    bh_gpio_virtual_t gpio;
    bh_gpio_virtual_config_t vcfg;
    bh_gpio_controller_id_t ctrl = 0u;
    bh_gpio_handle_t button;
    bh_gpio_handle_t led;
    bh_gpio_subscription_desc_t sdesc;
    bh_gpio_event_t ev;
    uint32_t sub = 0u;
    uint32_t tick = 100u;
    uint32_t raw_events = 0u;
    uint32_t suppressed = 0u;
    bool stable = false;
    bool changed = false;
    bool led_raw = false;
    int rc;

    (void)bh_gpio_core_reset();
    (void)bh_gpio_event_reset();
    (void)bh_gpio_debounce_reset_all();
    (void)bh_pinctrl_reset();

    vcfg.num_pins = 4u;
    vcfg.capabilities = 0u;
    vcfg.initial_input_mask = 0u;
    vcfg.initial_output_mask = 0u;
    rc = bh_gpio_virtual_init(&gpio, &vcfg);
    if (rc != 0) return 1;
    rc = bh_gpio_virtual_register(&gpio, &ctrl);
    if (rc != 0) return 1;

    rc = bh_gpio_pin_acquire(ctrl, 0u, OWNER_BUTTON, NULL, &button);
    if (rc != 0) return 1;
    rc = bh_gpio_pin_set_irq(&button, BH_GPIO_TRIGGER_RISING | BH_GPIO_TRIGGER_FALLING,
                             true);
    if (rc != 0) return 1;
    sdesc.handle = button;
    sdesc.triggers = BH_GPIO_TRIGGER_RISING | BH_GPIO_TRIGGER_FALLING;
    sdesc.coalesce = false;
    rc = bh_gpio_event_subscribe(&sdesc, &sub);
    if (rc != 0) return 1;

    rc = bh_gpio_pin_acquire(ctrl, 1u, OWNER_LED, NULL, &led);
    if (rc != 0) return 1;
    rc = bh_gpio_pin_init_output(&led, false);
    if (rc != 0) return 1;

    rc = bh_gpio_debounce_configure(ctrl, 0u, 25u, true);
    if (rc != 0) return 1;
    rc = bh_gpio_debounce_reset(ctrl, 0u, false);
    if (rc != 0) return 1;

    printf("[demo] virtual button and LED acquired on controller %u\n",
           (unsigned)ctrl);

    /* 1. Virtual push button changes state with mechanical bounce. */
    rc = bh_gpio_virtual_simulate_bounce(&gpio, 0u, true, 6u, 4u, &tick);
    if (rc != 0) return 1;
    printf("[demo] bounce sequence finished at tick %u (raw level high)\n",
           (unsigned)(tick - 4u));

    /* 2. Consumer drains raw edge events and feeds the debounce engine. */
    while (bh_gpio_event_poll(sub, &ev) == 0) {
        bool level = (ev.kind == BH_GPIO_TRIGGER_RISING ||
                      ev.kind == BH_GPIO_TRIGGER_LEVEL_HIGH);
        raw_events++;
        rc = bh_gpio_debounce_feed(ctrl, 0u, level, ev.timestamp,
                                   &stable, &changed);
        if (rc != 0) return 1;
        if (!changed) suppressed++;
        printf("[demo] raw edge %s at tick %u -> stable=%d changed=%d\n",
               level ? "rising" : "falling", (unsigned)ev.timestamp,
               stable ? 1 : 0, changed ? 1 : 0);
    }
    printf("[demo] raw edges=%u, unstable transitions filtered=%u\n",
           (unsigned)raw_events, (unsigned)suppressed);

    /* 3. Advance the injected clock past the debounce interval, then publish
     * the validated transition as a GPIO event. */
    tick = 124u + 25u;
    rc = bh_gpio_debounce_feed(ctrl, 0u, true, tick, &stable, &changed);
    if (rc != 0) return 1;
    if (!changed || !stable) {
        fprintf(stderr, "[demo] debounce did not validate the transition\n");
        return 1;
    }
    rc = bh_gpio_event_publish(&button, BH_GPIO_TRIGGER_RISING, tick);
    if (rc != 0) return 1;
    rc = bh_gpio_event_poll(sub, &ev);
    if (rc != 0) return 1;
    printf("[demo] validated GPIO event delivered: pin=%u kind=%u tick=%u\n",
           (unsigned)ev.pin, (unsigned)ev.kind, (unsigned)ev.timestamp);

    /* 4. Consumer changes the LED output. */
    rc = bh_gpio_pin_write(&led, true);
    if (rc != 0) return 1;
    rc = bh_gpio_virtual_get_output(&gpio, 1u, &led_raw);
    if (rc != 0) return 1;
    printf("[demo] LED output driven high: %s\n", led_raw ? "yes" : "no");
    if (!led_raw) return 1;

    (void)bh_gpio_event_unsubscribe(sub);
    (void)bh_gpio_pin_release(&button);
    (void)bh_gpio_pin_release(&led);
    (void)bh_gpio_virtual_unregister(&gpio);
    printf("[demo] GPIO_BUTTON_LED_DEMO_PASS\n");
    return 0;
}
