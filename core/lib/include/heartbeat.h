#ifndef BHARAT_LIB_HEARTBEAT_H
#define BHARAT_LIB_HEARTBEAT_H

#include <stdint.h>
#include <bharat/uapi/safety/bh_watchdog.h>

/* Watches one task or program that has to report once in every period. All times are
 * monotonic nanoseconds of the watcher, never a time that the watched program sent.
 * NULL arguments are ignored or fail closed. */
void bh_heartbeat_start(bh_watchdog_heartbeat_t *beat, uint32_t task_id, uint64_t period_ns,
                        uint64_t now_ns);

/* Accepts only a report with a time newer than last_seen_ns. A duplicate or older
 * report neither moves the deadline nor clears missed_count. */
void bh_heartbeat_seen(bh_watchdog_heartbeat_t *beat, uint64_t now_ns);

/* OK within the period, LATE after one, MISSED after more, and EXPIRED once more than
 * allowed_misses periods went by without a report. Sets missed_count to the number of
 * periods, and stops at allowed_misses + 1 (saturated to UINT32_MAX when it cannot be
 * represented). Expiry is decided before that count saturation, so a count that cannot
 * be represented never hides an expired heartbeat.
 *
 * The work is bounded: a fixed at most 97 small loop iterations for a late heartbeat,
 * independent of elapsed time and allowed_misses. There is no heap use and no 64-bit
 * division helper call. */
bh_watchdog_status_t bh_heartbeat_check(bh_watchdog_heartbeat_t *beat, uint32_t allowed_misses,
                                        uint64_t now_ns);

#endif
