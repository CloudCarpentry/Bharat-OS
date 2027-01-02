#include "services/time_sync/ntp_timestamp.h"
#include <limits.h>

bool bh_ntp_add_i64(int64_t a, int64_t b, int64_t *out) {
    if (!out) {
        return false;
    }
    if ((b > 0 && a > INT64_MAX - b) || (b < 0 && a < INT64_MIN - b)) {
        return false;
    }
    *out = a + b;
    return true;
}

bool bh_ntp_sub_i64(int64_t a, int64_t b, int64_t *out) {
    if (!out) {
        return false;
    }
    if ((b < 0 && a > INT64_MAX + b) || (b > 0 && a < INT64_MIN + b)) {
        return false;
    }
    *out = a - b;
    return true;
}

bool bh_ntp_abs_i64(int64_t a, uint64_t *out) {
    if (!out) {
        return false;
    }
    if (a < 0) {
        if (a == INT64_MIN) {
            *out = (uint64_t)INT64_MAX + 1u;
        } else {
            *out = (uint64_t)(-a);
        }
    } else {
        *out = (uint64_t)a;
    }
    return true;
}

bool bh_ntp_ts_diff_ns(uint64_t a, uint64_t b, int64_t *out_ns) {
    if (!out_ns) {
        return false;
    }
    bool negative = a < b;
    uint64_t mag = negative ? (b - a) : (a - b);
    /* Half an era is the maximum unambiguous distance. */
    if (mag > 0x8000000000000000ULL) {
        return false;
    }
    uint64_t whole = mag >> 32;
    uint64_t frac = mag & 0xffffffffULL;
    uint64_t frac_ns = (frac * 1000000000ULL) >> 32;
    uint64_t abs_ns = whole * 1000000000ULL + frac_ns;
    if (abs_ns > (uint64_t)INT64_MAX) {
        return false;
    }
    *out_ns = negative ? -(int64_t)abs_ns : (int64_t)abs_ns;
    return true;
}

bool bh_ntp_to_civil(uint64_t ntp_ts, uint8_t era, bh_ntp_civil_t *out) {
    if (!out || era > 1u) {
        return false;
    }
    uint64_t sec32 = ntp_ts >> 32;
    uint64_t frac = ntp_ts & 0xffffffffULL;
    int64_t total_sec = (int64_t)era * BH_NTP_ERA_SECONDS + (int64_t)sec32;
    int64_t unix_sec = total_sec - (int64_t)BH_NTP_EPOCH_OFFSET_SECONDS;
    out->seconds = unix_sec;
    out->nanoseconds = (uint32_t)((frac * 1000000000ULL) >> 32);
    return true;
}

bool bh_ntp_from_civil(const bh_ntp_civil_t *in, uint8_t era, uint64_t *out_ntp) {
    if (!in || !out_ntp || era > 1u || in->nanoseconds >= 1000000000u) {
        return false;
    }
    int64_t total;
    if (!bh_ntp_add_i64(in->seconds, (int64_t)BH_NTP_EPOCH_OFFSET_SECONDS, &total)) {
        return false;
    }
    if (total < 0) {
        return false;
    }
    uint64_t total_u = (uint64_t)total;
    uint64_t era_base = (uint64_t)era << 32;
    uint64_t era_end = era_base + (1ULL << 32);
    if (total_u < era_base || total_u >= era_end) {
        return false;
    }
    uint64_t sec32 = total_u - era_base;
    uint64_t frac = ((uint64_t)in->nanoseconds << 32) / 1000000000ULL;
    *out_ntp = (sec32 << 32) | (frac & 0xffffffffULL);
    return true;
}

bool bh_ntp_resolve_era(uint64_t ntp_ts, int64_t reference_unix_seconds,
                        uint64_t max_error_seconds, uint8_t *out_era,
                        bh_ntp_civil_t *out_civil) {
    if (!out_era || !out_civil) {
        return false;
    }
    uint64_t limit = max_error_seconds;
    if (limit > (uint64_t)BH_NTP_ERA_SECONDS / 2u) {
        limit = (uint64_t)BH_NTP_ERA_SECONDS / 2u;
    }

    bool found = false;
    uint64_t best_diff = UINT64_MAX;
    uint8_t best_era = 0u;
    bh_ntp_civil_t best_civil = {0, 0};

    for (uint8_t era = 0u; era <= 1u; era++) {
        bh_ntp_civil_t c;
        if (!bh_ntp_to_civil(ntp_ts, era, &c)) {
            continue;
        }
        int64_t diff_signed;
        if (!bh_ntp_sub_i64(c.seconds, reference_unix_seconds, &diff_signed)) {
            continue;
        }
        uint64_t diff;
        bh_ntp_abs_i64(diff_signed, &diff);
        if (diff > limit) {
            continue;
        }
        if (!found || diff < best_diff) {
            found = true;
            best_diff = diff;
            best_era = era;
            best_civil = c;
        }
    }
    if (!found) {
        return false;
    }
    *out_era = best_era;
    *out_civil = best_civil;
    return true;
}

uint64_t bh_ntp_fixed16_to_ns(uint32_t raw) {
    uint64_t whole = raw >> 16;
    uint64_t frac = raw & 0xffffu;
    return whole * 1000000000ULL + ((frac * 1000000000ULL) >> 16);
}

bool bh_ntp_signed_fixed16_to_ns(int32_t raw, int64_t *out_ns) {
    if (!out_ns || raw < 0) {
        return false;
    }
    *out_ns = (int64_t)bh_ntp_fixed16_to_ns((uint32_t)raw);
    return true;
}

uint64_t bh_ntp_precision_to_ns(int8_t precision) {
    if (precision >= 0) {
        if (precision > 30) {
            return 1000000000ULL * 1000000000ULL;
        }
        return 1000000000ULL << (unsigned)precision;
    }
    unsigned shift = (unsigned)(-precision);
    if (precision <= -32) {
        return 0u;
    }
    if (shift >= 32u) {
        return 0u;
    }
    return 1000000000ULL >> shift;
}

bh_ntp_arith_status_t bh_ntp_compute_offset_delay(
    uint64_t t1, uint64_t t2, uint64_t t3, uint64_t t4,
    bh_ntp_offset_delay_t *out) {
    if (!out) {
        return BH_NTP_ARITH_OVERFLOW;
    }
    int64_t t2_t1, t3_t4, t4_t1, t3_t2;
    if (!bh_ntp_ts_diff_ns(t2, t1, &t2_t1) ||
        !bh_ntp_ts_diff_ns(t3, t4, &t3_t4) ||
        !bh_ntp_ts_diff_ns(t4, t1, &t4_t1) ||
        !bh_ntp_ts_diff_ns(t3, t2, &t3_t2)) {
        return BH_NTP_ARITH_OVERFLOW;
    }
    int64_t delay;
    if (!bh_ntp_sub_i64(t4_t1, t3_t2, &delay)) {
        return BH_NTP_ARITH_OVERFLOW;
    }
    if (delay < 0) {
        return BH_NTP_ARITH_NEGATIVE_DELAY;
    }
    int64_t sum;
    if (!bh_ntp_add_i64(t2_t1, t3_t4, &sum)) {
        return BH_NTP_ARITH_OVERFLOW;
    }
    out->offset_ns = sum / 2;
    out->delay_ns = delay;
    return BH_NTP_ARITH_OK;
}
