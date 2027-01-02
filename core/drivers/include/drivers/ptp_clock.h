#pragma once
/*
 * Explicit PTP hardware-clock backend contract.  No adjustment operation is
 * exposed here: this contract is acquisition and correlation only.
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    BH_PTP_CLOCK_AVAILABLE = 0,
    BH_PTP_CLOCK_UNSUPPORTED,
    BH_PTP_CLOCK_UNAVAILABLE,
    BH_PTP_CLOCK_ERROR
} bh_ptp_clock_status_t;

typedef struct {
    uint64_t seconds;
    uint32_t nanoseconds;
    uint64_t uncertainty_ns;
} bh_ptp_clock_timestamp_t;

typedef struct {
    bool hardware_timestamping;
    bool hardware_adjustment;
    bool cross_timestamp;
    uint32_t nic_device_id;
} bh_ptp_clock_capabilities_t;

typedef struct {
    uint64_t seconds;
    uint32_t nanoseconds;
    uint64_t uncertainty_ns;
} bh_ptp_clock_quality_t;

typedef struct {
    void *context;
    bh_ptp_clock_status_t (*discover)(void *context,
                                      bh_ptp_clock_capabilities_t *out);
    bh_ptp_clock_status_t (*get_timestamp)(void *context,
                                           bh_ptp_clock_timestamp_t *out);
    bh_ptp_clock_status_t (*get_quality)(void *context,
                                         bh_ptp_clock_quality_t *out);
    bh_ptp_clock_status_t (*cross_timestamp)(void *context,
                                             bh_ptp_clock_timestamp_t *device,
                                             uint64_t *monotonic_ns);
} bh_ptp_clock_backend_t;

void bh_ptp_clock_set_backend(const bh_ptp_clock_backend_t *backend);
bh_ptp_clock_status_t bh_ptp_clock_discover(bh_ptp_clock_capabilities_t *out);
bh_ptp_clock_status_t bh_ptp_clock_get_time(bh_ptp_clock_timestamp_t *out);
bh_ptp_clock_status_t bh_ptp_clock_get_quality(bh_ptp_clock_quality_t *out);
bh_ptp_clock_status_t bh_ptp_clock_cross_timestamp(
    bh_ptp_clock_timestamp_t *device, uint64_t *monotonic_ns);

/* Host-test deterministic backend.  Not a hardware implementation. */
void bh_ptp_clock_sim_init(uint64_t fixed_seconds, uint32_t fixed_nanoseconds,
                           uint64_t uncertainty_ns);
const bh_ptp_clock_backend_t *bh_ptp_clock_sim_backend(void);

/* Compatibility API retained by the existing driver; no mock success. */
typedef bh_ptp_clock_timestamp_t ptp_timestamp_t;
int ptp_clock_init(uint32_t nic_device_id);
int ptp_clock_get_time(ptp_timestamp_t *current_time);
