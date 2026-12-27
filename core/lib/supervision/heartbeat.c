#include <heartbeat.h>

void bh_heartbeat_start(bh_watchdog_heartbeat_t *beat, uint32_t task_id, uint64_t period_ns,
                        uint64_t now_ns) {
    beat->task_id = task_id;
    beat->period_ns = period_ns;
    beat->last_seen_ns = now_ns;
    beat->missed_count = 0U;
}

void bh_heartbeat_seen(bh_watchdog_heartbeat_t *beat, uint64_t now_ns) {
    if (now_ns > beat->last_seen_ns) beat->last_seen_ns = now_ns;
    beat->missed_count = 0U;
}

bh_watchdog_status_t bh_heartbeat_check(bh_watchdog_heartbeat_t *beat, uint32_t allowed_misses,
                                        uint64_t now_ns) {
    if (beat->period_ns == 0U) return BH_WATCHDOG_EXPIRED; /* nobody can keep that */
    if (now_ns <= beat->last_seen_ns) return BH_WATCHDOG_OK;
    /* Counted, because small programs have no 64-bit division */
    uint64_t rest = now_ns - beat->last_seen_ns;
    uint32_t missed = 0;
    while (rest > beat->period_ns && missed <= allowed_misses && missed != UINT32_MAX) {
        rest -= beat->period_ns;
        ++missed;
    }
    beat->missed_count = missed;
    if (missed == 0U) return BH_WATCHDOG_OK;
    if (missed > allowed_misses) return BH_WATCHDOG_EXPIRED;
    return missed == 1U ? BH_WATCHDOG_LATE : BH_WATCHDOG_MISSED;
}
