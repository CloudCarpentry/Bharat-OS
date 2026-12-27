#ifndef BHARAT_LIB_HEARTBEAT_H
#define BHARAT_LIB_HEARTBEAT_H

#include <stdint.h>
#include <bharat/uapi/safety/bh_watchdog.h>

/* Watches one task or program that has to report once in every period. All times are
 * monotonic nanoseconds of the watcher, never a time that the watched program sent. */
void bh_heartbeat_start(bh_watchdog_heartbeat_t *beat, uint32_t task_id, uint64_t period_ns,
                        uint64_t now_ns);
void bh_heartbeat_seen(bh_watchdog_heartbeat_t *beat, uint64_t now_ns);

/* OK within the period, LATE after one, MISSED after more, and EXPIRED once more than
 * allowed_misses periods went by without a report. Sets missed_count to the number of
 * periods, and counts no further than to EXPIRED. */
bh_watchdog_status_t bh_heartbeat_check(bh_watchdog_heartbeat_t *beat, uint32_t allowed_misses,
                                        uint64_t now_ns);

#endif
