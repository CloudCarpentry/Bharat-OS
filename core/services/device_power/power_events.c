#include "power_events.h"
#include <string.h>

void bh_power_event_queue_init(bh_power_event_queue_t *q) {
    if (!q) {
        return;
    }
    memset(q, 0, sizeof(*q));
}

void bh_power_event_queue_push(bh_power_event_queue_t *q,
                               bh_power_event_type_t type,
                               uint8_t data_source,
                               uint8_t severity,
                               int32_t arg0,
                               int32_t arg1,
                               uint64_t timestamp_ns) {
    if (!q) {
        return;
    }
    if (q->count >= BH_DEV_PWR_EVENT_QUEUE_CAP) {
        q->head = (q->head + 1U) % BH_DEV_PWR_EVENT_QUEUE_CAP;
        q->count--;
    }
    bh_power_event_v1_t *ev = &q->items[q->tail];
    ev->seq = ++q->next_seq;
    ev->type = (uint8_t)type;
    ev->data_source = data_source;
    ev->severity = severity;
    ev->reserved = 0U;
    ev->arg0 = arg0;
    ev->arg1 = arg1;
    ev->timestamp_ns = timestamp_ns;
    q->tail = (q->tail + 1U) % BH_DEV_PWR_EVENT_QUEUE_CAP;
    q->count++;
}

bh_pwr_status_t bh_power_event_queue_pop(bh_power_event_queue_t *q, bh_power_event_v1_t *out) {
    if (!q || !out) {
        return BH_PWR_ERR_INVALID_ARG;
    }
    if (q->count == 0U) {
        return BH_PWR_ERR_NOT_FOUND;
    }
    *out = q->items[q->head];
    q->head = (q->head + 1U) % BH_DEV_PWR_EVENT_QUEUE_CAP;
    q->count--;
    return BH_PWR_OK;
}
