#ifndef BHARAT_POWER_STATE_H
#define BHARAT_POWER_STATE_H

#include "power_backend.h"
#include "power_events.h"

#define BH_MAX_WAKE_LOCKS 16U

typedef struct bh_power_state_machine {
    bh_power_profile_t requested_profile;
    bh_power_profile_t active_profile;
    bh_device_lifecycle_state_t lifecycle_state;
    bh_wake_source_t last_wake_source;

    uint32_t wake_lock_bitmap;
    uint32_t suspend_reject_count;
    uint32_t backend_failure_count;
    uint32_t supported_wake_sources_mask;

    uint8_t thermal_limited;
    uint8_t critical_protected;
    uint8_t shutdown_recommended;
} bh_power_state_machine_t;

void bh_power_state_init(bh_power_state_machine_t *sm, uint32_t supported_wake_sources_mask);

bh_pwr_status_t bh_power_state_set_profile(bh_power_state_machine_t *sm,
                                           bh_power_profile_t profile,
                                           bh_power_event_queue_t *events,
                                           uint8_t data_source,
                                           uint64_t now_ns);

bh_pwr_status_t bh_power_state_acquire_wake_lock(bh_power_state_machine_t *sm, uint32_t lock_id);
bh_pwr_status_t bh_power_state_release_wake_lock(bh_power_state_machine_t *sm, uint32_t lock_id);
uint32_t bh_power_state_wake_lock_count(const bh_power_state_machine_t *sm);

bh_pwr_status_t bh_power_state_request_lifecycle(bh_power_state_machine_t *sm,
                                                 const bh_power_backend_t *backend,
                                                 bh_device_lifecycle_state_t target,
                                                 bh_power_event_queue_t *events,
                                                 uint8_t data_source,
                                                 uint64_t now_ns);

bh_pwr_status_t bh_power_state_signal_wake(bh_power_state_machine_t *sm,
                                           const bh_power_backend_t *backend,
                                           bh_wake_source_t wake_source,
                                           bh_power_event_queue_t *events,
                                           uint8_t data_source,
                                           uint64_t now_ns);

void bh_power_state_apply_conditions(bh_power_state_machine_t *sm,
                                     uint8_t external_power,
                                     uint8_t thermal_hot_or_crit,
                                     uint8_t critical_power_or_thermal,
                                     bh_power_event_queue_t *events,
                                     uint8_t data_source,
                                     uint64_t now_ns);

#endif /* BHARAT_POWER_STATE_H */
