#pragma once
/*
 * BH-TIME-002A: checked NTP timestamp, offset and fixed-point arithmetic.
 * No mandatory floating point. No implicit calendar era resolution.
 */
#include <stdbool.h>
#include <stdint.h>

#define BH_NTP_EPOCH_OFFSET_SECONDS 2208988800ULL /* 1900-01-01 to 1970-01-01 */
#define BH_NTP_ERA_SECONDS 4294967296LL            /* 2^32 seconds per era */

typedef struct {
    int64_t seconds;   /* Unix seconds, may be negative before 1970 */
    uint32_t nanoseconds; /* [0, 999999999] */
} bh_ntp_civil_t;

typedef enum {
    BH_NTP_ARITH_OK = 0,
    BH_NTP_ARITH_OVERFLOW,
    BH_NTP_ARITH_NEGATIVE_DELAY
} bh_ntp_arith_status_t;

typedef struct {
    int64_t offset_ns; /* server clock minus client clock */
    int64_t delay_ns;  /* round-trip delay */
} bh_ntp_offset_delay_t;

bool bh_ntp_add_i64(int64_t a, int64_t b, int64_t *out);
bool bh_ntp_sub_i64(int64_t a, int64_t b, int64_t *out);
bool bh_ntp_abs_i64(int64_t a, uint64_t *out);

/* Difference a - b in nanoseconds; false on overflow/ambiguity (> half era). */
bool bh_ntp_ts_diff_ns(uint64_t a, uint64_t b, int64_t *out_ns);

/*
 * Convert NTP timestamp to civil time with an explicitly supplied era.
 * Only era 0 (1900-2036) and era 1 (2036-2172) are accepted.
 */
bool bh_ntp_to_civil(uint64_t ntp_ts, uint8_t era, bh_ntp_civil_t *out);

/* Convert civil time to an NTP timestamp in an explicitly supplied era. */
bool bh_ntp_from_civil(const bh_ntp_civil_t *in, uint8_t era, uint64_t *out_ntp);

/*
 * Resolve the era from an explicitly supplied credible reference time.
 * Returns false if neither era 0 nor era 1 is within max_error_seconds of
 * the reference, or if the result is farther than half an era (ambiguous).
 */
bool bh_ntp_resolve_era(uint64_t ntp_ts, int64_t reference_unix_seconds,
                        uint64_t max_error_seconds, uint8_t *out_era,
                        bh_ntp_civil_t *out_civil);

/* Unsigned 16.16 fixed point (root dispersion) to nanoseconds. */
uint64_t bh_ntp_fixed16_to_ns(uint32_t raw);
/* Signed 16.16 fixed point (root delay); negative is invalid. */
bool bh_ntp_signed_fixed16_to_ns(int32_t raw, int64_t *out_ns);
/* NTP precision exponent (seconds = 2^precision) to nanoseconds. */
uint64_t bh_ntp_precision_to_ns(int8_t precision);

/*
 * RFC 5905 offset and delay from client/server timestamps:
 * T1=client transmit, T2=server receive, T3=server transmit, T4=client receive.
 * delay = (T4 - T1) - (T3 - T2)
 * offset = ((T2 - T1) + (T3 - T4)) / 2
 */
bh_ntp_arith_status_t bh_ntp_compute_offset_delay(
    uint64_t t1, uint64_t t2, uint64_t t3, uint64_t t4,
    bh_ntp_offset_delay_t *out);
