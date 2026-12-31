#ifndef BHARAT_STACKS_MODBUS_DEVICE_HEALTH_H
#define BHARAT_STACKS_MODBUS_DEVICE_HEALTH_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Reusable, fixed-size device health state machine.
 * No dynamic allocation, no threads, no POSIX dependencies. */

typedef enum {
    BH_DEVICE_HEALTH_STATE_INITIALIZING = 0,
    BH_DEVICE_HEALTH_STATE_HEALTHY = 1,
    BH_DEVICE_HEALTH_STATE_DEGRADED = 2,
    BH_DEVICE_HEALTH_STATE_OFFLINE = 3,
    BH_DEVICE_HEALTH_STATE_RECOVERING = 4
} bh_device_health_state_t;

/* State-name aliases. */
#define BH_DEVICE_HEALTH_INITIALIZING BH_DEVICE_HEALTH_STATE_INITIALIZING
#define BH_DEVICE_HEALTH_HEALTHY BH_DEVICE_HEALTH_STATE_HEALTHY
#define BH_DEVICE_HEALTH_DEGRADED BH_DEVICE_HEALTH_STATE_DEGRADED
#define BH_DEVICE_HEALTH_OFFLINE BH_DEVICE_HEALTH_STATE_OFFLINE
#define BH_DEVICE_HEALTH_RECOVERING BH_DEVICE_HEALTH_STATE_RECOVERING

typedef enum {
    BH_DEVICE_HEALTH_REASON_NONE = 0,
    BH_DEVICE_HEALTH_REASON_TRANSPORT = 1,
    BH_DEVICE_HEALTH_REASON_TIMEOUT = 2,
    BH_DEVICE_HEALTH_REASON_CRC = 3,
    BH_DEVICE_HEALTH_REASON_BAD_UNIT = 4,
    BH_DEVICE_HEALTH_REASON_BAD_LENGTH = 5,
    BH_DEVICE_HEALTH_REASON_BAD_FRAME = 6,
    BH_DEVICE_HEALTH_REASON_INVALID_MEASUREMENT = 7,
    BH_DEVICE_HEALTH_REASON_STALE = 8,
    BH_DEVICE_HEALTH_REASON_CLOCK_REGRESSION = 9
} bh_device_health_reason_t;

typedef struct {
    uint32_t failure_threshold;      /* consecutive failures -> DEGRADED */
    uint32_t offline_threshold;      /* consecutive failures -> OFFLINE */
    uint32_t recovery_threshold;     /* consecutive successes -> HEALTHY */
    uint64_t recovery_interval_ns;   /* min spacing between recovery attempts */
} bh_device_health_config_t;

typedef struct {
    bh_device_health_state_t state;
    bh_device_health_reason_t last_failure_reason;

    /* Configurable thresholds (copied at init). */
    uint32_t failure_threshold;
    uint32_t offline_threshold;
    uint32_t recovery_threshold;
    uint64_t recovery_interval_ns;

    uint32_t consecutive_successes;
    uint32_t consecutive_failures;
    uint32_t consecutive_validation_failures;

    uint64_t last_success_ns;
    uint64_t last_failure_ns;
    uint64_t last_state_change_ns;
    uint64_t next_recovery_ns;

    /* Compact diagnostic counters. */
    uint64_t poll_attempts;
    uint64_t valid_measurements;
    uint64_t invalid_measurements;
    uint64_t communication_failures;
    uint64_t crc_failures;
    uint64_t timeout_events;
    uint64_t recovery_events;
    uint64_t missed_poll_intervals;
    uint64_t state_transitions;
} bh_device_health_t;

/* Initialisation. now_ns is the current monotonic time. */
void bh_device_health_init(bh_device_health_t *health,
                           const bh_device_health_config_t *config,
                           uint64_t now_ns);

/* Record one poll attempt. */
void bh_device_health_record_poll(bh_device_health_t *health);

/* Record a successful measurement. now_ns is monotonic. */
void bh_device_health_record_success(bh_device_health_t *health, uint64_t now_ns);

/* Record a failed measurement. is_validation true for invalid data,
 * is_crc true for CRC failure, is_timeout true for timeout. */
void bh_device_health_record_failure(bh_device_health_t *health,
                                     uint64_t now_ns,
                                     bh_device_health_reason_t reason,
                                     bool is_validation,
                                     bool is_crc,
                                     bool is_timeout);

/* Convenience combined observer. */
void bh_device_health_observe(bh_device_health_t *health,
                              bool success,
                              bh_device_health_reason_t reason,
                              bool is_validation,
                              bool is_crc,
                              bool is_timeout,
                              uint64_t now_ns);

/* Query. */
bh_device_health_state_t bh_device_health_get_state(const bh_device_health_t *health);

/* Returns true when a poll attempt is allowed now (recovery interval respected). */
bool bh_device_health_should_poll(const bh_device_health_t *health, uint64_t now_ns);

/* Accounts missed intervals between last scheduled time and now. Returns count added. */
uint64_t bh_device_health_account_missed(bh_device_health_t *health,
                                         uint64_t last_scheduled_ns,
                                         uint64_t now_ns,
                                         uint64_t interval_ns);

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_STACKS_MODBUS_DEVICE_HEALTH_H */
