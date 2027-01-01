#include "bharat/stacks/modbus/polling.h"

static uint64_t polling_saturating_add(uint64_t a, uint64_t b) {
    return a > UINT64_MAX - b ? UINT64_MAX : a + b;
}

static void polling_saturating_increment(uint64_t *value) {
    if (*value != UINT64_MAX) (*value)++;
}

static void polling_saturating_accumulate(uint64_t *value, uint64_t addend) {
    *value = *value > UINT64_MAX - addend ? UINT64_MAX : *value + addend;
}

static void polling_defer_until_recovery(bh_energy_polling_t *polling,
                                         uint64_t recovery_deadline_ns) {
    if (recovery_deadline_ns <= polling->next_deadline_ns) return;
    polling->next_deadline_ns = recovery_deadline_ns;
    polling->last_scheduled_ns =
        recovery_deadline_ns >= polling->interval_ns
            ? recovery_deadline_ns - polling->interval_ns
            : 0U;
    polling->deadline_saturated = recovery_deadline_ns == UINT64_MAX;
}

bool bh_energy_polling_init(bh_energy_polling_t *polling,
                            uint64_t interval_ns,
                            uint64_t now_ns) {
    if (!polling || interval_ns == 0U) return false;

    *polling = (bh_energy_polling_t){0};
    polling->interval_ns = interval_ns;
    polling->last_scheduled_ns = now_ns;
    polling->last_now_ns = now_ns;
    polling->next_deadline_ns = polling_saturating_add(now_ns, interval_ns);
    polling->deadline_saturated = polling->next_deadline_ns == UINT64_MAX &&
                                  now_ns > UINT64_MAX - interval_ns;
    polling->initialized = true;
    return true;
}

bh_energy_poll_step_result_t bh_energy_polling_step(bh_energy_polling_t *polling,
                                                    bh_energy_monitor_t *monitor,
                                                    uint64_t now_ns,
                                                    bh_energy_sample_t *sample,
                                                    bh_modbus_status_t *poll_status) {
    if (!polling || !polling->initialized || !monitor || !sample || !poll_status) {
        return BH_ENERGY_POLL_STEP_ERROR;
    }
    if (polling->exhausted) return BH_ENERGY_POLL_STEP_ERROR;

    if (now_ns < polling->last_now_ns) {
        polling_saturating_increment(&polling->clock_regressions);
        polling->last_now_ns = now_ns;
        polling->last_scheduled_ns = now_ns;
        polling->next_deadline_ns = polling_saturating_add(now_ns, polling->interval_ns);
        polling->deadline_saturated =
            polling->next_deadline_ns == UINT64_MAX &&
            now_ns > UINT64_MAX - polling->interval_ns;
        return BH_ENERGY_POLL_STEP_CLOCK_RESET;
    }
    polling->last_now_ns = now_ns;
    if (now_ns < polling->next_deadline_ns) return BH_ENERGY_POLL_STEP_WAIT;

    if (!bh_energy_monitor_should_poll(monitor, now_ns)) {
        polling_defer_until_recovery(polling, monitor->health.next_recovery_ns);
        return BH_ENERGY_POLL_STEP_RECOVERY_WAIT;
    }

    const uint64_t prior_scheduled_ns = polling->last_scheduled_ns;
    const uint64_t late_ns = now_ns - polling->next_deadline_ns;
    const uint64_t missed = late_ns / polling->interval_ns;
    polling_saturating_accumulate(&polling->missed_periods, missed);

    const uint64_t remainder_ns = late_ns % polling->interval_ns;
    polling->last_scheduled_ns = now_ns - remainder_ns;
    const uint64_t next_deadline_ns =
        polling_saturating_add(polling->last_scheduled_ns, polling->interval_ns);
    polling->deadline_saturated =
        next_deadline_ns == UINT64_MAX &&
        polling->last_scheduled_ns > UINT64_MAX - polling->interval_ns;
    polling->next_deadline_ns = next_deadline_ns;

    (void)bh_energy_monitor_account_missed(monitor, prior_scheduled_ns, now_ns);
    *poll_status = bh_energy_monitor_poll(monitor, sample);

    if (polling->deadline_saturated) polling->exhausted = true;
    return BH_ENERGY_POLL_STEP_COMPLETED;
}

uint64_t bh_energy_polling_next_deadline(const bh_energy_polling_t *polling) {
    return polling && polling->initialized ? polling->next_deadline_ns : 0U;
}
