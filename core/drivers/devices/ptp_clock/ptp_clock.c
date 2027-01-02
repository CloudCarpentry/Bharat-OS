#include "drivers/ptp_clock.h"

static bh_ptp_clock_backend_t g_backend;
static bh_ptp_clock_backend_t g_sim_backend;
static bh_ptp_clock_timestamp_t g_sim_timestamp;
static bh_ptp_clock_quality_t g_sim_quality;
static bool g_sim_available;

static bh_ptp_clock_status_t sim_discover(void *ctx,
                                          bh_ptp_clock_capabilities_t *out) {
    (void)ctx;
    if (!out) return BH_PTP_CLOCK_ERROR;
    *out = (bh_ptp_clock_capabilities_t){0};
    out->hardware_timestamping = true;
    out->cross_timestamp = true;
    out->nic_device_id = 0u;
    return g_sim_available ? BH_PTP_CLOCK_AVAILABLE : BH_PTP_CLOCK_UNAVAILABLE;
}

static bh_ptp_clock_status_t sim_timestamp(void *ctx,
                                           bh_ptp_clock_timestamp_t *out) {
    (void)ctx;
    if (!g_sim_available) return BH_PTP_CLOCK_UNAVAILABLE;
    if (!out) return BH_PTP_CLOCK_ERROR;
    *out = g_sim_timestamp;
    return BH_PTP_CLOCK_AVAILABLE;
}

static bh_ptp_clock_status_t sim_quality(void *ctx,
                                         bh_ptp_clock_quality_t *out) {
    (void)ctx;
    if (!g_sim_available) return BH_PTP_CLOCK_UNAVAILABLE;
    if (!out) return BH_PTP_CLOCK_ERROR;
    out->seconds = g_sim_timestamp.seconds;
    out->nanoseconds = g_sim_timestamp.nanoseconds;
    out->uncertainty_ns = g_sim_timestamp.uncertainty_ns;
    return BH_PTP_CLOCK_AVAILABLE;
}

static bh_ptp_clock_status_t sim_cross(void *ctx,
                                        bh_ptp_clock_timestamp_t *device,
                                        uint64_t *monotonic_ns) {
    bh_ptp_clock_status_t st = sim_timestamp(ctx, device);
    if (st != BH_PTP_CLOCK_AVAILABLE || !monotonic_ns) return st;
    *monotonic_ns = g_sim_quality.seconds * UINT64_C(1000000000) +
                    g_sim_quality.nanoseconds;
    return BH_PTP_CLOCK_AVAILABLE;
}

void bh_ptp_clock_set_backend(const bh_ptp_clock_backend_t *backend) {
    g_backend = (bh_ptp_clock_backend_t){0};
    if (backend) g_backend = *backend;
}

bh_ptp_clock_status_t bh_ptp_clock_discover(bh_ptp_clock_capabilities_t *out) {
    if (!g_backend.discover) return BH_PTP_CLOCK_UNSUPPORTED;
    return g_backend.discover(g_backend.context, out);
}

bh_ptp_clock_status_t bh_ptp_clock_get_time(bh_ptp_clock_timestamp_t *out) {
    if (!out) return BH_PTP_CLOCK_ERROR;
    *out = (bh_ptp_clock_timestamp_t){0};
    if (!g_backend.get_timestamp) return BH_PTP_CLOCK_UNSUPPORTED;
    return g_backend.get_timestamp(g_backend.context, out);
}

bh_ptp_clock_status_t bh_ptp_clock_get_quality(bh_ptp_clock_quality_t *out) {
    if (!out) return BH_PTP_CLOCK_ERROR;
    *out = (bh_ptp_clock_quality_t){0};
    if (!g_backend.get_quality) return BH_PTP_CLOCK_UNSUPPORTED;
    return g_backend.get_quality(g_backend.context, out);
}

bh_ptp_clock_status_t bh_ptp_clock_cross_timestamp(
    bh_ptp_clock_timestamp_t *device, uint64_t *monotonic_ns) {
    if (!device || !monotonic_ns) return BH_PTP_CLOCK_ERROR;
    *device = (bh_ptp_clock_timestamp_t){0};
    if (!g_backend.cross_timestamp) return BH_PTP_CLOCK_UNSUPPORTED;
    return g_backend.cross_timestamp(g_backend.context, device, monotonic_ns);
}

void bh_ptp_clock_sim_init(uint64_t fixed_seconds, uint32_t fixed_nanoseconds,
                           uint64_t uncertainty_ns) {
    if (fixed_nanoseconds >= 1000000000u) return;
    g_sim_backend = (bh_ptp_clock_backend_t){0};
    g_sim_backend.context = NULL;
    g_sim_backend.discover = sim_discover;
    g_sim_backend.get_timestamp = sim_timestamp;
    g_sim_backend.get_quality = sim_quality;
    g_sim_backend.cross_timestamp = sim_cross;
    g_sim_timestamp.seconds = fixed_seconds;
    g_sim_timestamp.nanoseconds = fixed_nanoseconds;
    g_sim_timestamp.uncertainty_ns = uncertainty_ns;
    g_sim_quality.seconds = fixed_seconds;
    g_sim_quality.nanoseconds = fixed_nanoseconds;
    g_sim_quality.uncertainty_ns = uncertainty_ns;
    g_sim_available = true;
    bh_ptp_clock_set_backend(&g_sim_backend);
}

const bh_ptp_clock_backend_t *bh_ptp_clock_sim_backend(void) {
    return g_sim_available ? &g_sim_backend : NULL;
}

int ptp_clock_init(uint32_t nic_device_id) {
    bh_ptp_clock_capabilities_t caps;
    bh_ptp_clock_status_t st = bh_ptp_clock_discover(&caps);
    if (st != BH_PTP_CLOCK_AVAILABLE) return -1;
    if (!caps.hardware_timestamping) return -1;
    (void)nic_device_id;
    return 0;
}

int ptp_clock_get_time(ptp_timestamp_t *current_time) {
    if (!current_time) return -1;
    return bh_ptp_clock_get_time(current_time) == BH_PTP_CLOCK_AVAILABLE ? 0 : -1;
}
