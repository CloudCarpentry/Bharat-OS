#pragma once
/*
 * Fixed-point PTP timestamp arithmetic for host simulation and protocol
 * estimation.  Uses checked integer operations and no floating point.
 */
#include <stdbool.h>
#include <stdint.h>

typedef enum {
    BH_PTP_ARITH_OK = 0,
    BH_PTP_ARITH_OVERFLOW,
    BH_PTP_ARITH_RANGE,
    BH_PTP_ARITH_NEGATIVE_DELAY
} bh_ptp_arith_status_t;

typedef struct {
    int64_t offset_ns;
    int64_t path_delay_ns;
    uint64_t uncertainty_ns;
} bh_ptp_offset_delay_t;

bool bh_ptp_add_i64(int64_t a, int64_t b, int64_t *out);
bool bh_ptp_sub_i64(int64_t a, int64_t b, int64_t *out);
bool bh_ptp_ts_to_ns(uint64_t seconds, uint32_t nanoseconds,
                     int64_t *out_ns);
bool bh_ptp_ns_to_ts(int64_t ns, uint64_t *seconds,
                     uint32_t *nanoseconds);
bool bh_ptp_correction_to_ns(int64_t correction_raw, int64_t *out_ns);
bh_ptp_arith_status_t bh_ptp_compute_offset_delay(
    int64_t t1_ns, int64_t t2_ns, int64_t t3_ns, int64_t t4_ns,
    int64_t sync_correction_ns, int64_t response_correction_ns,
    bh_ptp_offset_delay_t *out);
