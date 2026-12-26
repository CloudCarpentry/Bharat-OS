#include "services/time_sync/time_sync.h"
#include <limits.h>
#include <stddef.h>
#include <stdint.h>

time_quality_t time_sync_evaluate_quality(const time_sync_status_t *status,
                                          uint64_t now_ns,
                                          uint64_t max_age_ns,
                                          int64_t max_abs_drift_ppb) {
    if (!status || status->quality == TIME_QUALITY_UNSYNCED) {
        return TIME_QUALITY_UNSYNCED;
    }
    if (now_ns < status->monotonic_ns) {
        return TIME_QUALITY_UNSYNCED;
    }
    if (max_age_ns > 0U && (now_ns - status->monotonic_ns) > max_age_ns) {
        return TIME_QUALITY_LOCAL; /* Holdover: reference update is stale */
    }
    if (status->quality == TIME_QUALITY_DISCIPLINED && max_abs_drift_ppb > 0) {
        int64_t d = status->estimated_drift_ppb;
        if (d == INT64_MIN || (d < 0 ? -d : d) > max_abs_drift_ppb) {
            return TIME_QUALITY_LOCAL;
        }
    }
    return status->quality;
}
