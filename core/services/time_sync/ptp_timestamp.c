#include "services/time_sync/ptp_timestamp.h"
#include "services/time_sync/ptp_packet.h"
#include <limits.h>

bool bh_ptp_add_i64(int64_t a, int64_t b, int64_t *out) {
    if (!out) return false;
    if ((b > 0 && a > INT64_MAX - b) ||
        (b < 0 && a < INT64_MIN - b)) return false;
    *out = a + b;
    return true;
}

bool bh_ptp_sub_i64(int64_t a, int64_t b, int64_t *out) {
    if (!out) return false;
    if ((b > 0 && a < INT64_MIN + b) ||
        (b < 0 && a > INT64_MAX + b)) return false;
    *out = a - b;
    return true;
}

bool bh_ptp_ts_to_ns(uint64_t seconds, uint32_t nanoseconds,
                     int64_t *out_ns) {
    if (!out_ns || nanoseconds >= 1000000000u ||
        seconds > (uint64_t)(INT64_MAX / (int64_t)1000000000LL)) return false;
    int64_t sec_ns = (int64_t)seconds * (int64_t)1000000000LL;
    return bh_ptp_add_i64(sec_ns, (int64_t)nanoseconds, out_ns);
}

bool bh_ptp_ns_to_ts(int64_t ns, uint64_t *seconds,
                     uint32_t *nanoseconds) {
    if (!seconds || !nanoseconds || ns < 0) return false;
    *seconds = (uint64_t)ns / 1000000000ULL;
    *nanoseconds = (uint32_t)((uint64_t)ns % 1000000000ULL);
    return true;
}

bool bh_ptp_correction_to_ns(int64_t correction_raw, int64_t *out_ns) {
    if (!out_ns) return false;
    if (correction_raw >= 0) {
        int64_t quotient = correction_raw / (int64_t)65536;
        int64_t remainder = correction_raw % (int64_t)65536;
        if (quotient > 0 && remainder >= 32768) ++quotient;
        *out_ns = quotient;
        return true;
    }
    int64_t mag = -(correction_raw + 1) + 1;
    if (mag < 0) return false;
    int64_t quotient = mag / (int64_t)65536;
    int64_t remainder = mag % (int64_t)65536;
    if (remainder >= 32768) ++quotient;
    if (quotient > INT64_MAX) return false;
    *out_ns = -quotient;
    return true;
}

bh_ptp_arith_status_t bh_ptp_compute_offset_delay(
    int64_t t1_ns, int64_t t2_ns, int64_t t3_ns, int64_t t4_ns,
    int64_t sync_correction_ns, int64_t response_correction_ns,
    bh_ptp_offset_delay_t *out) {
    if (!out) return BH_PTP_ARITH_OVERFLOW;
    int64_t forward, reverse, delay, offset;
    if (!bh_ptp_sub_i64(t2_ns, t1_ns, &forward) ||
        !bh_ptp_sub_i64(t4_ns, t3_ns, &reverse) ||
        !bh_ptp_sub_i64(forward, sync_correction_ns, &forward) ||
        !bh_ptp_sub_i64(reverse, response_correction_ns, &reverse))
        return BH_PTP_ARITH_OVERFLOW;
    if (!bh_ptp_add_i64(forward, reverse, &delay)) return BH_PTP_ARITH_OVERFLOW;
    if (delay < 0) return BH_PTP_ARITH_NEGATIVE_DELAY;
    if (delay & 1) delay++; /* round positive half upward */
    delay /= 2;

    int64_t forward_minus_reverse;
    if (!bh_ptp_sub_i64(forward, reverse, &forward_minus_reverse))
        return BH_PTP_ARITH_OVERFLOW;
    if (forward_minus_reverse & 1) forward_minus_reverse++;
    offset = forward_minus_reverse / 2;
    out->offset_ns = offset;
    out->path_delay_ns = delay;
    out->uncertainty_ns = 0u;
    return BH_PTP_ARITH_OK;
}
