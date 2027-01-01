#include "bharat/stacks/modbus/device_health.h"

static uint64_t dh_saturating_add(uint64_t a, uint64_t b) {
    return a > UINT64_MAX - b ? UINT64_MAX : a + b;
}

static void dh_saturating_increment(uint64_t *value) {
    if (*value != UINT64_MAX) (*value)++;
}

static void dh_transition(bh_device_health_t *h, bh_device_health_state_t next,
                          uint64_t now_ns) {
    if (!h || h->state == next) return;
    h->state = next;
    h->last_state_change_ns = now_ns;
    dh_saturating_increment(&h->state_transitions);
    if (next == BH_DEVICE_HEALTH_STATE_RECOVERING) {
        dh_saturating_increment(&h->recovery_events);
    }
}

void bh_device_health_init(bh_device_health_t *health,
                           const bh_device_health_config_t *config,
                           uint64_t now_ns) {
    if (!health) return;
    *health = (bh_device_health_t){0};
    if (config) {
        health->failure_threshold = config->failure_threshold ? config->failure_threshold : 2u;
        health->offline_threshold = config->offline_threshold ? config->offline_threshold : 5u;
        health->recovery_threshold = config->recovery_threshold ? config->recovery_threshold : 2u;
        health->recovery_interval_ns = config->recovery_interval_ns ? config->recovery_interval_ns : 1000000000ULL;
    } else {
        health->failure_threshold = 2u;
        health->offline_threshold = 5u;
        health->recovery_threshold = 2u;
        health->recovery_interval_ns = 1000000000ULL;
    }
    if (health->offline_threshold < health->failure_threshold) {
        health->offline_threshold = health->failure_threshold;
    }
    health->state = BH_DEVICE_HEALTH_STATE_INITIALIZING;
    health->last_state_change_ns = now_ns;
    health->next_recovery_ns = now_ns;
}

void bh_device_health_record_poll(bh_device_health_t *health) {
    if (!health) return;
    dh_saturating_increment(&health->poll_attempts);
}

void bh_device_health_record_success(bh_device_health_t *health, uint64_t now_ns) {
    if (!health) return;
    if (health->consecutive_successes != UINT32_MAX) health->consecutive_successes++;
    health->consecutive_failures = 0u;
    health->consecutive_validation_failures = 0u;
    health->last_success_ns = now_ns;
    health->last_failure_reason = BH_DEVICE_HEALTH_REASON_NONE;

    if (health->state == BH_DEVICE_HEALTH_STATE_INITIALIZING) {
        if (health->consecutive_successes >= 1u) {
            dh_transition(health, BH_DEVICE_HEALTH_STATE_HEALTHY, now_ns);
        }
    } else if (health->state == BH_DEVICE_HEALTH_STATE_RECOVERING) {
        if (health->consecutive_successes >= health->recovery_threshold) {
            dh_transition(health, BH_DEVICE_HEALTH_STATE_HEALTHY, now_ns);
        }
    } else if (health->state == BH_DEVICE_HEALTH_STATE_DEGRADED ||
               health->state == BH_DEVICE_HEALTH_STATE_OFFLINE) {
        dh_transition(health, BH_DEVICE_HEALTH_STATE_RECOVERING, now_ns);
        if (health->recovery_threshold <= 1u) {
            dh_transition(health, BH_DEVICE_HEALTH_STATE_HEALTHY, now_ns);
        }
    } else {
        /* HEALTHY stays HEALTHY. */
    }
    dh_saturating_increment(&health->valid_measurements);
}

void bh_device_health_record_failure(bh_device_health_t *health,
                                     uint64_t now_ns,
                                     bh_device_health_reason_t reason,
                                     bool is_validation,
                                     bool is_crc,
                                     bool is_timeout) {
    if (!health) return;
    if (health->consecutive_failures != UINT32_MAX) health->consecutive_failures++;
    health->consecutive_successes = 0u;
    if (is_validation && health->consecutive_validation_failures != UINT32_MAX) {
        health->consecutive_validation_failures++;
    }
    health->last_failure_ns = now_ns;
    health->last_failure_reason = reason;

    if (is_crc) dh_saturating_increment(&health->crc_failures);
    if (is_timeout) dh_saturating_increment(&health->timeout_events);
    if (is_validation) dh_saturating_increment(&health->invalid_measurements);
    else dh_saturating_increment(&health->communication_failures);

    if (health->state == BH_DEVICE_HEALTH_STATE_INITIALIZING) {
        if (health->consecutive_failures >= health->failure_threshold) {
            dh_transition(health, BH_DEVICE_HEALTH_STATE_DEGRADED, now_ns);
        }
    } else if (health->state == BH_DEVICE_HEALTH_STATE_HEALTHY) {
        if (health->consecutive_failures >= health->offline_threshold) {
            dh_transition(health, BH_DEVICE_HEALTH_STATE_OFFLINE, now_ns);
            health->next_recovery_ns = dh_saturating_add(now_ns, health->recovery_interval_ns);
        } else if (health->consecutive_failures >= health->failure_threshold) {
            dh_transition(health, BH_DEVICE_HEALTH_STATE_DEGRADED, now_ns);
        }
    } else if (health->state == BH_DEVICE_HEALTH_STATE_DEGRADED) {
        if (health->consecutive_failures >= health->offline_threshold) {
            dh_transition(health, BH_DEVICE_HEALTH_STATE_OFFLINE, now_ns);
            health->next_recovery_ns = dh_saturating_add(now_ns, health->recovery_interval_ns);
        }
    } else if (health->state == BH_DEVICE_HEALTH_STATE_RECOVERING) {
        if (health->consecutive_failures >= health->offline_threshold) {
            dh_transition(health, BH_DEVICE_HEALTH_STATE_OFFLINE, now_ns);
            health->next_recovery_ns = dh_saturating_add(now_ns, health->recovery_interval_ns);
        } else if (health->consecutive_failures >= health->failure_threshold) {
            dh_transition(health, BH_DEVICE_HEALTH_STATE_DEGRADED, now_ns);
        }
    } else if (health->state == BH_DEVICE_HEALTH_STATE_OFFLINE) {
        health->next_recovery_ns = dh_saturating_add(now_ns, health->recovery_interval_ns);
    }
}

void bh_device_health_observe(bh_device_health_t *health,
                              bool success,
                              bh_device_health_reason_t reason,
                              bool is_validation,
                              bool is_crc,
                              bool is_timeout,
                              uint64_t now_ns) {
    if (!health) return;
    bh_device_health_record_poll(health);
    if (success) {
        bh_device_health_record_success(health, now_ns);
    } else {
        bh_device_health_record_failure(health, now_ns, reason, is_validation,
                                       is_crc, is_timeout);
    }
}

bh_device_health_state_t bh_device_health_get_state(const bh_device_health_t *health) {
    if (!health) return BH_DEVICE_HEALTH_STATE_INITIALIZING;
    return health->state;
}

bool bh_device_health_should_poll(const bh_device_health_t *health, uint64_t now_ns) {
    if (!health) return true;
    if (health->state != BH_DEVICE_HEALTH_STATE_OFFLINE) return true;
    return now_ns >= health->next_recovery_ns;
}

uint64_t bh_device_health_account_missed(bh_device_health_t *health,
                                         uint64_t last_scheduled_ns,
                                         uint64_t now_ns,
                                         uint64_t interval_ns) {
    if (!health || interval_ns == 0u) return 0u;
    if (now_ns <= last_scheduled_ns) return 0u;
    uint64_t elapsed = now_ns - last_scheduled_ns;
    uint64_t missed = elapsed / interval_ns;
    if (missed == 0u) return 0u;
    /* Avoid counting the current due interval. */
    if (missed > 0u) missed -= 1u;
    if (missed == 0u) return 0u;
    health->missed_poll_intervals =
        dh_saturating_add(health->missed_poll_intervals, missed);
    return missed;
}
