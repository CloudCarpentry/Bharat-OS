#ifndef BHARAT_DRIVER_GPIO_EVENT_H
#define BHARAT_DRIVER_GPIO_EVENT_H

#include "gpio_core.h"

/*
 * Architecture-independent GPIO edge/level event engine.
 *
 * Event channels are bounded per-subscription ring queues. The interrupt-facing
 * entry point bh_gpio_event_irq_notify() only records events. Consumers drain
 * events with bh_gpio_event_poll() and do the debounce or policy work in
 * thread context.
 *
 * Event kinds use the BH_GPIO_TRIGGER_* bit values so subscription masks and
 * event kinds share one encoding.
 */

typedef struct {
    bh_gpio_controller_id_t controller_id;
    uint32_t pin;
    uint32_t pin_generation;
    uint32_t timestamp;   /* injected monotonic tick count */
    uint32_t sequence;
    uint8_t kind;         /* BH_GPIO_TRIGGER_* value */
    uint8_t reserved[3];
} bh_gpio_event_t;

typedef struct {
    bh_gpio_handle_t handle;
    uint32_t triggers;    /* mask of BH_GPIO_TRIGGER_* */
    bool coalesce;        /* coalesce duplicate pending pin+kind events */
} bh_gpio_subscription_desc_t;

typedef struct {
    uint32_t pending;
    uint32_t delivered;
    uint32_t dropped;
    uint32_t coalesced;
    uint32_t queue_capacity;
} bh_gpio_event_stats_t;

int gpio_event_init(void);
int bh_gpio_event_subscribe(const bh_gpio_subscription_desc_t *desc,
                            uint32_t *out_subscription_id);
int bh_gpio_event_unsubscribe(uint32_t subscription_id);
/* Non-blocking pop. Returns -SYS_EAGAIN when the queue is empty. */
int bh_gpio_event_poll(uint32_t subscription_id, bh_gpio_event_t *out_event);
int bh_gpio_event_get_stats(uint32_t subscription_id, bh_gpio_event_stats_t *out_stats);
/* True while the subscription record is active and its pin handle is live. */
int bh_gpio_event_subscription_active(uint32_t subscription_id, bool *out_active);

/*
 * Interrupt-facing backend entry point. Bounded, non-blocking, no allocation.
 * Must be called from the GPIO ISR (or a deferred context with the same
 * single-producer guarantee). tick is the injected monotonic timestamp.
 */
void bh_gpio_event_irq_notify(bh_gpio_controller_id_t controller_id, uint32_t pin,
                              uint32_t trigger, uint32_t tick);

/*
 * Consumer-context publish of a validated transition (for example after the
 * debounce engine accepts it). Validates that the handle still owns the pin.
 */
int bh_gpio_event_publish(const bh_gpio_handle_t *handle, uint32_t trigger,
                          uint32_t tick);

int bh_gpio_event_reset(void);
/* Static memory report: total bytes and bytes per subscription queue. */
int bh_gpio_event_get_footprint(uint32_t *out_total, uint32_t *out_per_queue);

#endif /* BHARAT_DRIVER_GPIO_EVENT_H */
