#ifndef BHARAT_POWER_EVENTS_H
#define BHARAT_POWER_EVENTS_H

#include "bharat_power_policy_v1.h"
#include "bharat_battery_v1.h"

#define BH_DEV_PWR_EVENT_QUEUE_CAP 32U

typedef struct bh_power_event_queue {
    bh_power_event_v1_t items[BH_DEV_PWR_EVENT_QUEUE_CAP];
    uint32_t head;
    uint32_t tail;
    uint32_t count;
    uint32_t next_seq;
} bh_power_event_queue_t;

void bh_power_event_queue_init(bh_power_event_queue_t *q);
void bh_power_event_queue_push(bh_power_event_queue_t *q,
                               bh_power_event_type_t type,
                               uint8_t data_source,
                               uint8_t severity,
                               int32_t arg0,
                               int32_t arg1,
                               uint64_t timestamp_ns);
bh_pwr_status_t bh_power_event_queue_pop(bh_power_event_queue_t *q, bh_power_event_v1_t *out);

#endif /* BHARAT_POWER_EVENTS_H */
