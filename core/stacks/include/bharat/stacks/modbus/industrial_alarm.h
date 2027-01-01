#ifndef BHARAT_STACKS_MODBUS_INDUSTRIAL_ALARM_H
#define BHARAT_STACKS_MODBUS_INDUSTRIAL_ALARM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define BH_IND_MAX_RULES 16U
#define BH_IND_HISTORY_CAPACITY 16U
#define BH_IND_EVENT_CAPACITY 64U

typedef enum {
    BH_IND_STATUS_OK = 0,
    BH_IND_STATUS_INVALID_ARGUMENT = -1,
    BH_IND_STATUS_INVALID_CONFIG = -2,
    BH_IND_STATUS_NOT_FOUND = -3,
    BH_IND_STATUS_BUFFER_FULL = -4,
    BH_IND_STATUS_NO_CHANGE = -5,
    BH_IND_STATUS_SEQUENCE_WRAPPED = -6
} bh_ind_status_t;

typedef enum {
    BH_IND_SEVERITY_NORMAL = 0,
    BH_IND_SEVERITY_WARNING = 1,
    BH_IND_SEVERITY_CRITICAL = 2
} bh_ind_severity_t;

typedef enum {
    BH_IND_STATE_NORMAL = 0,
    BH_IND_STATE_PENDING = 1,
    BH_IND_STATE_ACTIVE = 2,
    BH_IND_STATE_ACKNOWLEDGED = 3,
    BH_IND_STATE_RECOVERY_PENDING = 4,
    BH_IND_STATE_CLEARED = 5,
    BH_IND_STATE_DATA_INVALID = 6
} bh_ind_state_t;

typedef enum {
    BH_IND_REASON_NONE = 0,
    BH_IND_REASON_HIGH_THRESHOLD = 1,
    BH_IND_REASON_LOW_THRESHOLD = 2,
    BH_IND_REASON_HYSTERESIS = 3,
    BH_IND_REASON_ACTIVATION_DEBOUNCE = 4,
    BH_IND_REASON_RECOVERY_DEBOUNCE = 5,
    BH_IND_REASON_MIN_DURATION = 6,
    BH_IND_REASON_INVALID_QUALITY = 7,
    BH_IND_REASON_STALE = 8,
    BH_IND_REASON_RATE_OF_CHANGE = 9,
    BH_IND_REASON_SUSTAINED_DEVIATION = 10,
    BH_IND_REASON_SENSOR_STUCK = 11,
    BH_IND_REASON_ACKNOWLEDGED = 12,
    BH_IND_REASON_CLEAR = 13,
    BH_IND_REASON_RESET = 14
} bh_ind_reason_t;

typedef enum {
    BH_IND_ANOMALY_NONE = 0,
    BH_IND_ANOMALY_EWMA = 1U << 0,
    BH_IND_ANOMALY_ROC = 1U << 1,
    BH_IND_ANOMALY_SUSTAINED = 1U << 2,
    BH_IND_ANOMALY_STUCK = 1U << 3
} bh_ind_anomaly_flags_t;

typedef struct {
    uint16_t rule_id;
    uint16_t equipment_id;
    uint16_t measurement_id;
    bool enabled;
    bool latched;
    bool require_valid_quality;
    bh_ind_severity_t warning_severity;
    bh_ind_severity_t critical_severity;
    int32_t low_threshold;
    int32_t high_threshold;
    uint32_t hysteresis;
    uint64_t activation_debounce_ns;
    uint64_t recovery_debounce_ns;
    uint64_t minimum_active_ns;
    uint64_t evaluation_interval_ns;
    uint32_t valid_quality_mask;
    uint32_t anomaly_flags;
    uint32_t ewma_alpha_milli;
    int32_t ewma_deviation_limit;
    int32_t rate_limit_milli_per_s;
    int32_t sustained_deviation_limit;
    uint32_t sustained_samples;
    uint32_t stuck_samples;
    int32_t stuck_limit;
    uint32_t stuck_consecutive_limit;
} bh_ind_alarm_rule_config_t;

typedef struct {
    bh_ind_alarm_rule_config_t config;
    bh_ind_state_t state;
    bh_ind_state_t previous_state;
    bh_ind_severity_t severity;
    bh_ind_reason_t last_reason;
    uint64_t entered_ns;
    uint64_t active_since_ns;
    uint64_t condition_since_ns;
    uint64_t recovery_since_ns;
    uint64_t last_evaluation_ns;
    uint64_t active_duration_ns;
    uint64_t sequence_activation;
    uint64_t sequence_acknowledgement;
    int32_t ewma_milli;
    int32_t last_value;
    int64_t rolling_sum;
    int64_t rolling_square_sum;
    uint32_t history_count;
    uint32_t history_next;
    int32_t history[BH_IND_HISTORY_CAPACITY];
    uint32_t sustained_count;
    uint32_t stuck_count;
    bool acknowledged;
    bool had_activation;
} bh_ind_alarm_rule_t;

typedef struct {
    uint64_t sequence;
    uint64_t timestamp_ns;
    uint16_t equipment_id;
    uint16_t measurement_id;
    uint16_t rule_id;
    bh_ind_state_t previous_state;
    bh_ind_state_t new_state;
    bh_ind_severity_t severity;
    int32_t observed_value;
    uint32_t quality;
    bh_ind_reason_t reason;
} bh_ind_alarm_event_t;

typedef struct {
    bh_ind_alarm_event_t entries[BH_IND_EVENT_CAPACITY];
    uint64_t next_sequence;
    uint64_t dropped;
    uint64_t sequence_wrapped;
    uint64_t emitted;
    uint32_t head;
    uint32_t count;
} bh_ind_alarm_journal_t;

typedef struct {
    bh_ind_alarm_rule_t rules[BH_IND_MAX_RULES];
    uint32_t rule_count;
    uint64_t evaluation_count;
    uint64_t invalid_data_count;
    uint64_t journal_events;
} bh_ind_alarm_engine_t;

typedef struct {
    int32_t rolling_mean_milli;
    int32_t rolling_variance_milli;
    int32_t ewma_milli;
    int32_t observed_rate_milli_per_s;
    bool stuck;
} bh_ind_anomaly_sample_t;

bh_ind_status_t bh_ind_alarm_engine_init(bh_ind_alarm_engine_t *engine,
                                         const bh_ind_alarm_rule_config_t *rules,
                                         uint32_t rule_count);

bh_ind_status_t bh_ind_alarm_evaluate(bh_ind_alarm_engine_t *engine,
                                      bh_ind_alarm_journal_t *journal,
                                      uint16_t rule_id,
                                      int32_t observed_value,
                                      uint32_t quality,
                                      uint64_t timestamp_ns,
                                      bh_ind_anomaly_sample_t *statistics);

bh_ind_status_t bh_ind_alarm_evaluate_all(bh_ind_alarm_engine_t *engine,
                                          bh_ind_alarm_journal_t *journal,
                                          uint16_t equipment_id,
                                          uint16_t measurement_id,
                                          int32_t observed_value,
                                          uint32_t quality,
                                          uint64_t timestamp_ns,
                                          bh_ind_anomaly_sample_t *statistics);

bh_ind_status_t bh_ind_alarm_acknowledge(bh_ind_alarm_engine_t *engine,
                                         bh_ind_alarm_journal_t *journal,
                                         uint16_t rule_id,
                                         uint64_t timestamp_ns);

bh_ind_status_t bh_ind_alarm_clear_latched(bh_ind_alarm_engine_t *engine,
                                           bh_ind_alarm_journal_t *journal,
                                           uint16_t rule_id,
                                           uint64_t timestamp_ns);

bh_ind_status_t bh_ind_alarm_reset(bh_ind_alarm_engine_t *engine,
                                   bh_ind_alarm_journal_t *journal,
                                   uint64_t timestamp_ns);

void bh_ind_alarm_journal_init(bh_ind_alarm_journal_t *journal);
uint32_t bh_ind_alarm_journal_count(const bh_ind_alarm_journal_t *journal);
bool bh_ind_alarm_journal_get(const bh_ind_alarm_journal_t *journal,
                              uint32_t index,
                              bh_ind_alarm_event_t *out);

const char *bh_ind_alarm_state_name(bh_ind_state_t state);
const char *bh_ind_alarm_reason_name(bh_ind_reason_t reason);
const char *bh_ind_alarm_severity_name(bh_ind_severity_t severity);

#ifdef __cplusplus
}
#endif

#endif
