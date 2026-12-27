#include "power_state.h"
#include <string.h>

static uint32_t popcount32(uint32_t v) {
    uint32_t c = 0U;
    while (v != 0U) {
        c += (v & 1U);
        v >>= 1U;
    }
    return c;
}

static void recompute_effective_profile(bh_power_state_machine_t *sm,
                                        uint8_t external_power,
                                        bh_power_event_queue_t *events,
                                        uint8_t data_source,
                                        uint64_t now_ns) {
    bh_power_profile_t prev = sm->active_profile;
    if (sm->lifecycle_state == BH_DEV_STATE_SUSPENDED) {
        sm->active_profile = BH_PWR_PROFILE_SUSPENDED;
    } else if (sm->thermal_limited) {
        sm->active_profile = BH_PWR_PROFILE_THERMAL_LIMITED;
    } else if (sm->critical_protected) {
        sm->active_profile = BH_PWR_PROFILE_ULTRA_SAVER;
    } else if (external_power && sm->requested_profile == BH_PWR_PROFILE_BALANCED) {
        sm->active_profile = BH_PWR_PROFILE_CHARGING;
    } else {
        sm->active_profile = sm->requested_profile;
    }

    if (events && prev != sm->active_profile) {
        bh_power_event_queue_push(events, BH_PWR_EVT_PROFILE_CHANGED, data_source,
                                  1U, (int32_t)prev, (int32_t)sm->active_profile, now_ns);
    }
}

void bh_power_state_init(bh_power_state_machine_t *sm, uint32_t supported_wake_sources_mask) {
    if (!sm) {
        return;
    }
    memset(sm, 0, sizeof(*sm));
    sm->requested_profile = BH_PWR_PROFILE_BALANCED;
    sm->active_profile = BH_PWR_PROFILE_BALANCED;
    sm->lifecycle_state = BH_DEV_STATE_ACTIVE;
    sm->last_wake_source = BH_WAKE_SRC_NONE;
    sm->supported_wake_sources_mask = supported_wake_sources_mask;
}

bh_pwr_status_t bh_power_state_set_profile(bh_power_state_machine_t *sm,
                                           bh_power_profile_t profile,
                                           bh_power_event_queue_t *events,
                                           uint8_t data_source,
                                           uint64_t now_ns) {
    if (!sm || profile > BH_PWR_PROFILE_ULTRA_SAVER) {
        return BH_PWR_ERR_INVALID_ARG;
    }
    sm->requested_profile = profile;
    recompute_effective_profile(sm, 0U, events, data_source, now_ns);
    return BH_PWR_OK;
}

bh_pwr_status_t bh_power_state_acquire_wake_lock(bh_power_state_machine_t *sm, uint32_t lock_id) {
    if (!sm || lock_id >= BH_MAX_WAKE_LOCKS) {
        return BH_PWR_ERR_INVALID_ARG;
    }
    sm->wake_lock_bitmap |= (1U << lock_id);
    return BH_PWR_OK;
}

bh_pwr_status_t bh_power_state_release_wake_lock(bh_power_state_machine_t *sm, uint32_t lock_id) {
    if (!sm || lock_id >= BH_MAX_WAKE_LOCKS) {
        return BH_PWR_ERR_INVALID_ARG;
    }
    sm->wake_lock_bitmap &= ~(1U << lock_id);
    return BH_PWR_OK;
}

uint32_t bh_power_state_wake_lock_count(const bh_power_state_machine_t *sm) {
    if (!sm) {
        return 0U;
    }
    return popcount32(sm->wake_lock_bitmap);
}

bh_pwr_status_t bh_power_state_request_lifecycle(bh_power_state_machine_t *sm,
                                                 const bh_power_backend_t *backend,
                                                 bh_device_lifecycle_state_t target,
                                                 bh_power_event_queue_t *events,
                                                 uint8_t data_source,
                                                 uint64_t now_ns) {
    if (!sm || !backend) {
        return BH_PWR_ERR_INVALID_ARG;
    }
    bh_device_lifecycle_state_t prev = sm->lifecycle_state;

    if (sm->critical_protected && target != BH_DEV_STATE_PROTECTED && target != BH_DEV_STATE_ACTIVE) {
        return BH_PWR_ERR_REJECTED;
    }

    switch (target) {
        case BH_DEV_STATE_ACTIVE:
            if (prev == BH_DEV_STATE_SUSPENDED) {
                return BH_PWR_ERR_BAD_STATE; /* Must go through signal_wake */
            }
            sm->lifecycle_state = BH_DEV_STATE_ACTIVE;
            break;

        case BH_DEV_STATE_SCREEN_DIMMED:
            if (prev != BH_DEV_STATE_ACTIVE && prev != BH_DEV_STATE_SCREEN_DIMMED) {
                return BH_PWR_ERR_BAD_STATE;
            }
            sm->lifecycle_state = BH_DEV_STATE_SCREEN_DIMMED;
            break;

        case BH_DEV_STATE_SCREEN_OFF:
            if (prev == BH_DEV_STATE_SUSPENDED || prev == BH_DEV_STATE_PROTECTED) {
                return BH_PWR_ERR_BAD_STATE;
            }
            sm->lifecycle_state = BH_DEV_STATE_SCREEN_OFF;
            break;

        case BH_DEV_STATE_SUSPENDED: {
            if (prev != BH_DEV_STATE_SCREEN_OFF && prev != BH_DEV_STATE_ACTIVE && prev != BH_DEV_STATE_SCREEN_DIMMED) {
                return BH_PWR_ERR_BAD_STATE;
            }
            /* Policy-level suspend inhibitors block actual system suspend */
            if (sm->wake_lock_bitmap != 0U) {
                sm->suspend_reject_count++;
                if (events) {
                    bh_power_event_queue_push(events, BH_PWR_EVT_SUSPEND_REJECTED, data_source,
                                              2U, (int32_t)BH_PWR_ERR_REJECTED, (int32_t)popcount32(sm->wake_lock_bitmap), now_ns);
                }
                return BH_PWR_ERR_REJECTED;
            }

            /* Enter SUSPEND_PENDING, then require confirmed backend suspend */
            sm->lifecycle_state = BH_DEV_STATE_SUSPEND_PENDING;
            bh_pwr_status_t st = (backend->ops && backend->ops->suspend)
                                     ? backend->ops->suspend(backend->ctx, (uint8_t)BH_DEV_STATE_SUSPENDED)
                                     : BH_PWR_ERR_UNSUPPORTED;
            if (st != BH_PWR_OK) {
                /* Rollback cleanly; never claim real suspend without backend confirmation */
                sm->lifecycle_state = prev;
                sm->suspend_reject_count++;
                if (st != BH_PWR_ERR_UNSUPPORTED) {
                    sm->backend_failure_count++;
                }
                if (events) {
                    bh_power_event_queue_push(events, BH_PWR_EVT_SUSPEND_REJECTED, data_source,
                                              2U, (int32_t)st, 0, now_ns);
                }
                return st;
            }
            sm->lifecycle_state = BH_DEV_STATE_SUSPENDED;
            recompute_effective_profile(sm, 0U, events, data_source, now_ns);
            break;
        }

        default:
            return BH_PWR_ERR_INVALID_ARG;
    }

    if (events && prev != sm->lifecycle_state) {
        bh_power_event_queue_push(events, BH_PWR_EVT_LIFECYCLE_CHANGED, data_source,
                                  1U, (int32_t)prev, (int32_t)sm->lifecycle_state, now_ns);
    }
    return BH_PWR_OK;
}

bh_pwr_status_t bh_power_state_signal_wake(bh_power_state_machine_t *sm,
                                           const bh_power_backend_t *backend,
                                           bh_wake_source_t wake_source,
                                           bh_power_event_queue_t *events,
                                           uint8_t data_source,
                                           uint64_t now_ns) {
    if (!sm || !backend || wake_source == BH_WAKE_SRC_NONE || wake_source > BH_WAKE_SRC_USER_INPUT) {
        return BH_PWR_ERR_INVALID_ARG;
    }
    if ((sm->supported_wake_sources_mask & (1U << (uint32_t)wake_source)) == 0U) {
        return BH_PWR_ERR_UNSUPPORTED;
    }
    if (sm->lifecycle_state != BH_DEV_STATE_SUSPENDED) {
        return BH_PWR_ERR_BAD_STATE;
    }

    sm->lifecycle_state = BH_DEV_STATE_WAKING;
    bh_pwr_status_t st = (backend->ops && backend->ops->resume)
                             ? backend->ops->resume(backend->ctx, (uint8_t)wake_source)
                             : BH_PWR_ERR_UNSUPPORTED;
    if (st != BH_PWR_OK) {
        sm->backend_failure_count++;
        return st;
    }
    sm->last_wake_source = wake_source;
    sm->lifecycle_state = BH_DEV_STATE_ACTIVE;
    recompute_effective_profile(sm, 0U, events, data_source, now_ns);
    if (events) {
        bh_power_event_queue_push(events, BH_PWR_EVT_LIFECYCLE_CHANGED, data_source,
                                  1U, (int32_t)BH_DEV_STATE_SUSPENDED, (int32_t)BH_DEV_STATE_ACTIVE, now_ns);
    }
    return BH_PWR_OK;
}

void bh_power_state_apply_conditions(bh_power_state_machine_t *sm,
                                     uint8_t external_power,
                                     uint8_t thermal_hot_or_crit,
                                     uint8_t critical_power_or_thermal,
                                     bh_power_event_queue_t *events,
                                     uint8_t data_source,
                                     uint64_t now_ns) {
    if (!sm) {
        return;
    }
    sm->thermal_limited = thermal_hot_or_crit ? 1U : 0U;
    if (critical_power_or_thermal) {
        if (!sm->critical_protected) {
            bh_device_lifecycle_state_t prev = sm->lifecycle_state;
            sm->critical_protected = 1U;
            sm->shutdown_recommended = 1U;
            sm->lifecycle_state = BH_DEV_STATE_PROTECTED;
            if (events) {
                bh_power_event_queue_push(events, BH_PWR_EVT_LIFECYCLE_CHANGED, data_source,
                                          3U, (int32_t)prev, (int32_t)BH_DEV_STATE_PROTECTED, now_ns);
                bh_power_event_queue_push(events, BH_PWR_EVT_SHUTDOWN_RECOMMENDED, data_source,
                                          3U, 0, 0, now_ns);
            }
        }
    } else if (sm->critical_protected) {
        /* Controlled recovery */
        sm->critical_protected = 0U;
        sm->shutdown_recommended = 0U;
        sm->lifecycle_state = BH_DEV_STATE_ACTIVE;
        if (events) {
            bh_power_event_queue_push(events, BH_PWR_EVT_LIFECYCLE_CHANGED, data_source,
                                      1U, (int32_t)BH_DEV_STATE_PROTECTED, (int32_t)BH_DEV_STATE_ACTIVE, now_ns);
        }
    }

    recompute_effective_profile(sm, external_power, events, data_source, now_ns);
}
