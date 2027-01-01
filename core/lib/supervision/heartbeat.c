#include <stddef.h>
#include <heartbeat.h>

/* All arithmetic is bounded and uses no 64-bit division helper. On small
 * freestanding targets a 64-bit divide would pull in a libgcc routine. */

/* Saturating a * b for 64-bit values, at most 64 iterations. */
static uint64_t mul_sat_u64(uint64_t a, uint64_t b) {
    uint64_t result = 0;
    while (b != 0U) {
        if ((b & 1U) != 0U) {
            if (result > UINT64_MAX - a) return UINT64_MAX;
            result += a;
        }
        b >>= 1;
        if (b != 0U) {
            if (a > UINT64_MAX - a) return UINT64_MAX;
            a += a;
        }
    }
    return result;
}

/* Unsigned 64-bit quotient by a non-zero divisor, exact for every value
 * including UINT64_MAX. At most 64 iterations, with a carry bit so that an
 * intermediate remainder shift cannot wrap. */
static uint64_t div_u64(uint64_t dividend, uint64_t divisor) {
    uint64_t quotient = 0;
    uint64_t remainder = 0;
    for (uint32_t i = 0; i < 64U; ++i) {
        const uint64_t carry = remainder >> 63;
        remainder = (remainder << 1) | (dividend >> 63);
        dividend <<= 1;
        quotient <<= 1;
        if (carry != 0U || remainder >= divisor) {
            remainder -= divisor;
            quotient |= 1U;
        }
    }
    return quotient;
}

void bh_heartbeat_start(bh_watchdog_heartbeat_t *beat, uint32_t task_id, uint64_t period_ns,
                        uint64_t now_ns) {
    if (beat == NULL) return;
    beat->task_id = task_id;
    beat->period_ns = period_ns;
    beat->last_seen_ns = now_ns;
    beat->missed_count = 0U;
}

void bh_heartbeat_seen(bh_watchdog_heartbeat_t *beat, uint64_t now_ns) {
    if (beat == NULL) return;
    /* Only a strictly newer report is a new report. A duplicate or a report
     * from the past changes neither the deadline nor the diagnostics. */
    if (now_ns <= beat->last_seen_ns) return;
    beat->last_seen_ns = now_ns;
    beat->missed_count = 0U;
}

bh_watchdog_status_t bh_heartbeat_check(bh_watchdog_heartbeat_t *beat, uint32_t allowed_misses,
                                        uint64_t now_ns) {
    if (beat == NULL) return BH_WATCHDOG_EXPIRED;
    if (beat->period_ns == 0U) return BH_WATCHDOG_EXPIRED; /* nobody can keep that */
    if (now_ns <= beat->last_seen_ns) return BH_WATCHDOG_OK;

    const uint64_t rest = now_ns - beat->last_seen_ns;
    if (rest <= beat->period_ns) {
        beat->missed_count = 0U;
        return BH_WATCHDOG_OK;
    }

    /* EXPIRED when rest > (allowed_misses + 1) * period_ns. The product
     * saturates, and the comparison uses the true product before any count
     * saturation, so an unrepresentable missed count cannot hide expiry. */
    const uint64_t periods = (uint64_t)allowed_misses + 1U;
    const uint64_t limit = mul_sat_u64(beat->period_ns, periods);
    if (rest > limit) {
        beat->missed_count = allowed_misses == UINT32_MAX ? UINT32_MAX : allowed_misses + 1U;
        return BH_WATCHDOG_EXPIRED;
    }

    /* rest - 1 >= period here, and the quotient is at most allowed_misses. */
    const uint64_t missed = div_u64(rest - 1U, beat->period_ns);
    beat->missed_count = (uint32_t)missed;
    if (missed == 0U) return BH_WATCHDOG_OK;
    return missed == 1U ? BH_WATCHDOG_LATE : BH_WATCHDOG_MISSED;
}
