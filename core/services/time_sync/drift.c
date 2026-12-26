#include "services/time_sync/time_sync.h"
#include <limits.h>
#include <stdbool.h>
#include <stddef.h>

static time_sync_status_t g_status = {
    .monotonic_ns = 0,
    .estimated_drift_ppb = 0,
    .quality = TIME_QUALITY_UNSYNCED
};

static bool g_has_baseline = false;
static uint64_t g_last_ref_ns = 0;
static uint64_t g_last_local_ns = 0;

void time_sync_reset(void) {
    g_status.monotonic_ns = 0;
    g_status.estimated_drift_ppb = 0;
    g_status.quality = TIME_QUALITY_UNSYNCED;
    g_has_baseline = false;
    g_last_ref_ns = 0;
    g_last_local_ns = 0;
}

int time_sync_get_status(time_sync_status_t *status) {
    if (!status) {
        return -1;
    }
    *status = g_status;
    return 0;
}

int time_sync_update_reference(uint64_t ref_time_ns, uint64_t local_time_ns) {
    if (!g_has_baseline) {
        g_has_baseline = true;
        g_last_ref_ns = ref_time_ns;
        g_last_local_ns = local_time_ns;
        g_status.monotonic_ns = local_time_ns;
        g_status.estimated_drift_ppb = 0;
        g_status.quality = TIME_QUALITY_LOCAL;
        return 0;
    }

    /* Reject non-monotonic or duplicate local timestamps without corrupting baseline. */
    if (local_time_ns <= g_last_local_ns) {
        return -1;
    }

    /* Overflow-safe 128-bit drift estimation in parts per billion (ppb). */
    __int128 ref_diff = (__int128)ref_time_ns - (__int128)g_last_ref_ns;
    __int128 loc_diff = (__int128)local_time_ns - (__int128)g_last_local_ns;
    __int128 delta = ref_diff - loc_diff;
    __int128 ppb = (delta * (__int128)1000000000LL) / loc_diff;

    if (ppb > (__int128)INT64_MAX) {
        ppb = (__int128)INT64_MAX;
    } else if (ppb < (__int128)INT64_MIN) {
        ppb = (__int128)INT64_MIN;
    }

    g_status.monotonic_ns = local_time_ns;
    g_status.estimated_drift_ppb = (int64_t)ppb;
    g_status.quality = TIME_QUALITY_DISCIPLINED;
    g_last_ref_ns = ref_time_ns;
    g_last_local_ns = local_time_ns;

    return 0;
}
