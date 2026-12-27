#ifndef BHARAT_CHARGING_POLICY_H
#define BHARAT_CHARGING_POLICY_H

#include "power_backend.h"
#include "power_events.h"

typedef struct bh_charging_policy {
    uint8_t  user_charging_enabled;
    uint8_t  charge_limit_pct;
    uint32_t user_max_current_ua;
    uint32_t thermal_cap_pct;
    bh_charger_info_v1_t last_charger;
    uint8_t  has_sample;
} bh_charging_policy_t;

void bh_charging_policy_init(bh_charging_policy_t *pol);

bh_pwr_status_t bh_charging_policy_apply(bh_charging_policy_t *pol,
                                         const bh_power_backend_t *backend,
                                         const bh_charging_policy_req_v1_t *req);

bh_pwr_status_t bh_charging_policy_set_thermal_cap(bh_charging_policy_t *pol,
                                                   const bh_power_backend_t *backend,
                                                   uint32_t cap_pct);

bh_pwr_status_t bh_charging_policy_poll(bh_charging_policy_t *pol,
                                        const bh_power_backend_t *backend,
                                        bh_power_event_queue_t *events,
                                        uint64_t now_ns,
                                        bh_charger_info_v1_t *out_info);

#endif /* BHARAT_CHARGING_POLICY_H */
