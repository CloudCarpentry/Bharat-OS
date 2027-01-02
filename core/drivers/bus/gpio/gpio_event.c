#include "gpio_event.h"
#include "gpio_internal.h"
#include "bharat/uapi/sys_errno.h"
#include <stddef.h>

typedef struct {
    bool active;
    uint32_t id;
    uint32_t generation;
    bh_gpio_handle_t handle;
    uint32_t triggers;
    bool coalesce;
    bh_gpio_event_t queue[BH_GPIO_EVENT_QUEUE_DEPTH];
    uint32_t head;
    uint32_t tail;
    uint32_t count;
    uint32_t next_sequence;
    uint32_t delivered;
    uint32_t dropped;
    uint32_t coalesced;
} gpio_subscription_t;

static gpio_subscription_t g_subs[BH_GPIO_MAX_SUBSCRIPTIONS];
static uint32_t g_next_sub_id = 1u;

static void reset_sub(gpio_subscription_t *sub) {
    uint32_t i;
    sub->active = false;
    sub->id = 0u;
    sub->generation = 0u;
    sub->handle.controller_id = 0u;
    sub->handle.pin = 0u;
    sub->handle.generation = 0u;
    sub->handle.owner = 0u;
    sub->triggers = 0u;
    sub->coalesce = false;
    sub->head = 0u;
    sub->tail = 0u;
    sub->count = 0u;
    sub->next_sequence = 1u;
    sub->delivered = 0u;
    sub->dropped = 0u;
    sub->coalesced = 0u;
    for (i = 0; i < BH_GPIO_EVENT_QUEUE_DEPTH; i++) {
        sub->queue[i].controller_id = 0u;
        sub->queue[i].pin = 0u;
        sub->queue[i].pin_generation = 0u;
        sub->queue[i].timestamp = 0u;
        sub->queue[i].sequence = 0u;
        sub->queue[i].kind = 0u;
        sub->queue[i].reserved[0] = 0u;
        sub->queue[i].reserved[1] = 0u;
        sub->queue[i].reserved[2] = 0u;
    }
}

/* Deactivate but keep the id so status queries can report inactive. */
static void deactivate_sub(gpio_subscription_t *sub) {
    uint32_t saved_id = sub->id;
    reset_sub(sub);
    sub->id = saved_id;
}

int gpio_event_init(void) {
    return bh_gpio_event_reset();
}

int bh_gpio_event_reset(void) {
    uint32_t i;
    for (i = 0; i < BH_GPIO_MAX_SUBSCRIPTIONS; i++) {
        reset_sub(&g_subs[i]);
    }
    g_next_sub_id = 1u;
    return 0;
}

static bool pin_live_for_handle(const bh_gpio_handle_t *h) {
    bh_gpio_pin_snapshot_t snap;
    int rc = bh_gpio_internal_pin_snapshot(h->controller_id, h->pin, &snap);
    if (rc) return false;
    if (snap.state != BH_GPIO_PIN_OWNED_GPIO) return false;
    if (snap.generation != h->generation) return false;
    if (snap.owner != h->owner) return false;
    return true;
}

int bh_gpio_event_subscribe(const bh_gpio_subscription_desc_t *desc,
                            uint32_t *out_subscription_id) {
    uint32_t i;
    if (!desc || !out_subscription_id) return -SYS_EINVAL;
    if (desc->triggers == 0u) return -SYS_EINVAL;
    {
        const uint32_t valid = BH_GPIO_TRIGGER_RISING | BH_GPIO_TRIGGER_FALLING |
                               BH_GPIO_TRIGGER_LEVEL_HIGH | BH_GPIO_TRIGGER_LEVEL_LOW;
        if ((desc->triggers & ~valid) != 0u) return -SYS_EINVAL;
    }
    if (!pin_live_for_handle(&desc->handle)) return -SYS_ENOENT;
    for (i = 0; i < BH_GPIO_MAX_SUBSCRIPTIONS; i++) {
        if (!g_subs[i].active) {
            gpio_subscription_t *sub = &g_subs[i];
            if (g_next_sub_id == 0u) g_next_sub_id = 1u;
            reset_sub(sub);
            sub->active = true;
            sub->id = g_next_sub_id++;
            sub->generation = 1u;
            sub->handle.controller_id = desc->handle.controller_id;
            sub->handle.pin = desc->handle.pin;
            sub->handle.generation = desc->handle.generation;
            sub->handle.owner = desc->handle.owner;
            sub->triggers = desc->triggers;
            sub->coalesce = desc->coalesce;
            *out_subscription_id = sub->id;
            return 0;
        }
    }
    return -SYS_ENOSPC;
}

int bh_gpio_event_unsubscribe(uint32_t subscription_id) {
    /* A stale/removed subscription returns ENOENT; a live one is cancelled. */
    uint32_t i;
    if (subscription_id == 0u) return -SYS_EINVAL;
    for (i = 0; i < BH_GPIO_MAX_SUBSCRIPTIONS; i++) {
        if (g_subs[i].id == subscription_id) {
            if (!g_subs[i].active) {
                /* Clear the id so a later subscription cannot alias it. */
                g_subs[i].id = 0u;
                return -SYS_ENOENT;
            }
            deactivate_sub(&g_subs[i]);
            return 0;
        }
    }
    return -SYS_ENOENT;
}

int bh_gpio_event_subscription_active(uint32_t subscription_id, bool *out_active) {
    uint32_t i;
    if (!out_active) return -SYS_EINVAL;
    *out_active = false;
    if (subscription_id == 0u) return -SYS_EINVAL;
    for (i = 0; i < BH_GPIO_MAX_SUBSCRIPTIONS; i++) {
        if (g_subs[i].id == subscription_id) {
            if (!g_subs[i].active) return 0;
            if (!pin_live_for_handle(&g_subs[i].handle)) {
                deactivate_sub(&g_subs[i]);
                return 0;
            }
            *out_active = true;
            return 0;
        }
    }
    return -SYS_ENOENT;
}

static void push_event(gpio_subscription_t *sub, uint32_t pin_generation,
                       uint32_t tick, uint32_t trigger) {
    uint32_t last;
    if (sub->coalesce && sub->count > 0u) {
        last = (sub->tail + BH_GPIO_EVENT_QUEUE_DEPTH - 1u) % BH_GPIO_EVENT_QUEUE_DEPTH;
        if (sub->queue[last].kind == (uint8_t)trigger &&
            sub->queue[last].pin == sub->handle.pin) {
            sub->queue[last].timestamp = tick;
            sub->coalesced++;
            return;
        }
    }
    if (sub->count >= BH_GPIO_EVENT_QUEUE_DEPTH) {
        sub->dropped++;
        return;
    }
    {
        bh_gpio_event_t *ev = &sub->queue[sub->tail];
        ev->controller_id = sub->handle.controller_id;
        ev->pin = sub->handle.pin;
        ev->pin_generation = pin_generation;
        ev->timestamp = tick;
        ev->sequence = sub->next_sequence++;
        ev->kind = (uint8_t)trigger;
        ev->reserved[0] = 0u;
        ev->reserved[1] = 0u;
        ev->reserved[2] = 0u;
        sub->tail = (sub->tail + 1u) % BH_GPIO_EVENT_QUEUE_DEPTH;
        sub->count++;
    }
}

/* Interrupt-facing. Bounded by BH_GPIO_MAX_SUBSCRIPTIONS. */
void bh_gpio_event_irq_notify(bh_gpio_controller_id_t controller_id, uint32_t pin,
                              uint32_t trigger, uint32_t tick) {
    bh_gpio_pin_snapshot_t snap;
    uint32_t i;
    if (trigger == 0u) return;
    if (bh_gpio_internal_pin_snapshot(controller_id, pin, &snap) != 0) return;
    if (snap.state != BH_GPIO_PIN_OWNED_GPIO) return;
    for (i = 0; i < BH_GPIO_MAX_SUBSCRIPTIONS; i++) {
        gpio_subscription_t *sub = &g_subs[i];
        if (!sub->active) continue;
        if (sub->handle.controller_id != controller_id) continue;
        if (sub->handle.pin != pin) continue;
        if (sub->handle.generation != snap.generation) continue;
        if (sub->handle.owner != snap.owner) continue;
        if ((sub->triggers & trigger) == 0u) continue;
        push_event(sub, snap.generation, tick, trigger);
    }
}

int bh_gpio_event_publish(const bh_gpio_handle_t *handle, uint32_t trigger,
                          uint32_t tick) {
    bh_gpio_pin_snapshot_t snap;
    uint32_t i;
    int rc;
    if (!handle || trigger == 0u) return -SYS_EINVAL;
    if (handle->controller_id == 0u || handle->owner == 0u) return -SYS_ENOENT;
    rc = bh_gpio_internal_pin_snapshot(handle->controller_id, handle->pin, &snap);
    if (rc) return rc;
    if (snap.state != BH_GPIO_PIN_OWNED_GPIO) return -SYS_ENOENT;
    if (snap.generation != handle->generation) return -SYS_ENOENT;
    if (snap.owner != handle->owner) return -SYS_EPERM;
    for (i = 0; i < BH_GPIO_MAX_SUBSCRIPTIONS; i++) {
        gpio_subscription_t *sub = &g_subs[i];
        if (!sub->active) continue;
        if (sub->handle.controller_id != handle->controller_id) continue;
        if (sub->handle.pin != handle->pin) continue;
        if (sub->handle.generation != handle->generation) continue;
        if (sub->handle.owner != handle->owner) continue;
        if ((sub->triggers & trigger) == 0u) continue;
        push_event(sub, snap.generation, tick, trigger);
    }
    return 0;
}

int bh_gpio_event_poll(uint32_t subscription_id, bh_gpio_event_t *out_event) {
    uint32_t i;
    if (!out_event) return -SYS_EINVAL;
    if (subscription_id == 0u) return -SYS_EINVAL;
    for (i = 0; i < BH_GPIO_MAX_SUBSCRIPTIONS; i++) {
        gpio_subscription_t *sub = &g_subs[i];
        if (sub->id != subscription_id) continue;
        if (!sub->active) return -SYS_ENOENT;
        if (!pin_live_for_handle(&sub->handle)) {
            deactivate_sub(sub);
            return -SYS_ENOENT;
        }
        /* Discard any queued events whose pin generation is no longer live. */
        while (sub->count > 0u) {
            const bh_gpio_event_t *head_ev = &sub->queue[sub->head];
            if (head_ev->pin_generation != sub->handle.generation) {
                sub->head = (sub->head + 1u) % BH_GPIO_EVENT_QUEUE_DEPTH;
                sub->count--;
                sub->dropped++;
                continue;
            }
            out_event->controller_id = head_ev->controller_id;
            out_event->pin = head_ev->pin;
            out_event->pin_generation = head_ev->pin_generation;
            out_event->timestamp = head_ev->timestamp;
            out_event->sequence = head_ev->sequence;
            out_event->kind = head_ev->kind;
            out_event->reserved[0] = 0u;
            out_event->reserved[1] = 0u;
            out_event->reserved[2] = 0u;
            sub->head = (sub->head + 1u) % BH_GPIO_EVENT_QUEUE_DEPTH;
            sub->count--;
            sub->delivered++;
            return 0;
        }
        return -SYS_EAGAIN;
    }
    return -SYS_ENOENT;
}

int bh_gpio_event_get_footprint(uint32_t *out_total, uint32_t *out_per_queue) {
    if (out_total) *out_total = (uint32_t)sizeof(g_subs);
    if (out_per_queue) {
        *out_per_queue = (uint32_t)sizeof(gpio_subscription_t);
    }
    return 0;
}

int bh_gpio_event_get_stats(uint32_t subscription_id, bh_gpio_event_stats_t *out_stats) {
    uint32_t i;
    if (!out_stats) return -SYS_EINVAL;
    if (subscription_id == 0u) return -SYS_EINVAL;
    for (i = 0; i < BH_GPIO_MAX_SUBSCRIPTIONS; i++) {
        gpio_subscription_t *sub = &g_subs[i];
        if (sub->id != subscription_id) continue;
        if (!sub->active) return -SYS_ENOENT;
        out_stats->pending = sub->count;
        out_stats->delivered = sub->delivered;
        out_stats->dropped = sub->dropped;
        out_stats->coalesced = sub->coalesced;
        out_stats->queue_capacity = BH_GPIO_EVENT_QUEUE_DEPTH;
        return 0;
    }
    return -SYS_ENOENT;
}
