#include "bharat/stacks/modbus/industrial_alarm.h"

#include <limits.h>

static void ind_zero(void *ptr, size_t size) {
    uint8_t *bytes = (uint8_t *)ptr;
    for (size_t i = 0U; i < size; ++i)
        bytes[i] = 0U;
}

static uint64_t ind_elapsed(uint64_t now, uint64_t then) {
    return now >= then ? now - then : 0U;
}

static int64_t ind_abs_i64(int64_t value) {
    return value >= 0 ? value : -value;
}

static uint64_t ind_udiv_u64(uint64_t dividend, uint64_t divisor) {
    if (divisor == 0U)
        return 0U;
    uint64_t quotient = 0U;
    uint64_t remainder = 0U;
    for (int bit = 63; bit >= 0; --bit) {
        remainder = (remainder << 1U) | ((dividend >> bit) & 1U);
        if (remainder >= divisor) {
            remainder -= divisor;
            quotient |= (UINT64_C(1) << bit);
        }
    }
    return quotient;
}

static int64_t ind_div_i64(int64_t dividend, int64_t divisor) {
    if (divisor == 0)
        return 0;
    bool negative = (dividend < 0) != (divisor < 0);
    uint64_t left = dividend < 0 ? (uint64_t)(-(dividend + 1)) + 1U
                                 : (uint64_t)dividend;
    uint64_t right = divisor < 0 ? (uint64_t)(-(divisor + 1)) + 1U
                                 : (uint64_t)divisor;
    uint64_t value = ind_udiv_u64(left, right);
    if (negative)
        return value == UINT64_MAX ? INT64_MIN : -(int64_t)value;
    return value > INT64_MAX ? INT64_MAX : (int64_t)value;
}

static bh_ind_status_t ind_append_event(bh_ind_alarm_engine_t *engine,
                                        bh_ind_alarm_journal_t *journal,
                                        bh_ind_alarm_rule_t *rule,
                                        bh_ind_state_t previous,
                                        bh_ind_reason_t reason,
                                        int32_t observed,
                                        uint32_t quality,
                                        uint64_t timestamp) {
    if (!journal)
        return BH_IND_STATUS_OK;
    if (journal->next_sequence == 0U)
        journal->next_sequence = 1U;
    bh_ind_alarm_event_t event = {
        .sequence = journal->next_sequence,
        .timestamp_ns = timestamp,
        .equipment_id = rule->config.equipment_id,
        .measurement_id = rule->config.measurement_id,
        .rule_id = rule->config.rule_id,
        .previous_state = previous,
        .new_state = rule->state,
        .severity = rule->severity,
        .observed_value = observed,
        .quality = quality,
        .reason = reason,
    };
    if (journal->count < BH_IND_EVENT_CAPACITY) {
        uint32_t index = (journal->head + journal->count) % BH_IND_EVENT_CAPACITY;
        journal->entries[index] = event;
        journal->count++;
    } else {
        journal->entries[journal->head] = event;
        journal->head = (journal->head + 1U) % BH_IND_EVENT_CAPACITY;
        journal->dropped++;
    }
    journal->emitted++;
    if (journal->next_sequence == UINT64_MAX) {
        journal->next_sequence = 1U;
        journal->sequence_wrapped++;
    } else {
        journal->next_sequence++;
    }
    if (engine)
        engine->journal_events++;
    return BH_IND_STATUS_OK;
}

static void ind_change_state(bh_ind_alarm_engine_t *engine,
                             bh_ind_alarm_journal_t *journal,
                             bh_ind_alarm_rule_t *rule,
                             bh_ind_state_t new_state,
                             bh_ind_reason_t reason,
                             int32_t observed,
                             uint32_t quality,
                             uint64_t timestamp) {
    bh_ind_state_t previous = rule->state;
    if (previous == new_state)
        return;
    rule->previous_state = previous;
    rule->state = new_state;
    rule->last_reason = reason;
    rule->entered_ns = timestamp;
    if (new_state == BH_IND_STATE_ACTIVE)
        rule->active_duration_ns = 0U;
    if (new_state == BH_IND_STATE_ACTIVE)
        rule->active_since_ns = timestamp;
    (void)ind_append_event(engine, journal, rule, previous, reason,
                           observed, quality, timestamp);
}

static bh_ind_status_t ind_find_rule(bh_ind_alarm_engine_t *engine,
                                     uint16_t rule_id,
                                     bh_ind_alarm_rule_t **out) {
    if (!engine)
        return BH_IND_STATUS_INVALID_ARGUMENT;
    for (uint32_t i = 0U; i < engine->rule_count; ++i) {
        if (engine->rules[i].config.rule_id == rule_id) {
            if (out)
                *out = &engine->rules[i];
            return BH_IND_STATUS_OK;
        }
    }
    return BH_IND_STATUS_NOT_FOUND;
}

static bool ind_config_valid(const bh_ind_alarm_rule_config_t *rule) {
    if (!rule || !rule->enabled)
        return rule == NULL ? false : true;
    if (rule->rule_id == 0U)
        return false;
    if (rule->low_threshold > rule->high_threshold)
        return false;
    if ((rule->hysteresis != 0U) &&
        ((rule->low_threshold < INT32_MIN + (int32_t)rule->hysteresis) ||
         (rule->high_threshold > INT32_MAX - (int32_t)rule->hysteresis)))
        return false;
    if ((rule->anomaly_flags & BH_IND_ANOMALY_SUSTAINED) != 0U &&
        rule->sustained_samples == 0U)
        return false;
    if ((rule->anomaly_flags & BH_IND_ANOMALY_STUCK) != 0U &&
        rule->stuck_consecutive_limit == 0U)
        return false;
    if ((rule->anomaly_flags & BH_IND_ANOMALY_EWMA) != 0U &&
        rule->ewma_alpha_milli > 1000U)
        return false;
    return true;
}

void bh_ind_alarm_journal_init(bh_ind_alarm_journal_t *journal) {
    if (!journal)
        return;
    ind_zero(journal, sizeof(*journal));
    journal->next_sequence = 1U;
}

uint32_t bh_ind_alarm_journal_count(const bh_ind_alarm_journal_t *journal) {
    return journal ? journal->count : 0U;
}

bool bh_ind_alarm_journal_get(const bh_ind_alarm_journal_t *journal,
                              uint32_t index,
                              bh_ind_alarm_event_t *out) {
    if (!journal || !out || index >= journal->count)
        return false;
    uint32_t position = (journal->head + index) % BH_IND_EVENT_CAPACITY;
    *out = journal->entries[position];
    return true;
}

bh_ind_status_t bh_ind_alarm_engine_init(bh_ind_alarm_engine_t *engine,
                                         const bh_ind_alarm_rule_config_t *rules,
                                         uint32_t rule_count) {
    if (!engine || (!rules && rule_count != 0U) ||
        rule_count > BH_IND_MAX_RULES)
        return BH_IND_STATUS_INVALID_ARGUMENT;
    ind_zero(engine, sizeof(*engine));
    engine->rule_count = rule_count;
    for (uint32_t i = 0U; i < rule_count; ++i) {
        if (!ind_config_valid(&rules[i]))
            return BH_IND_STATUS_INVALID_CONFIG;
        for (uint32_t j = 0U; j < i; ++j)
            if (engine->rules[j].config.rule_id == rules[i].rule_id)
                return BH_IND_STATUS_INVALID_CONFIG;
        engine->rules[i] = (bh_ind_alarm_rule_t){0};
        engine->rules[i].config = rules[i];
        engine->rules[i].state = BH_IND_STATE_NORMAL;
        engine->rules[i].previous_state = BH_IND_STATE_NORMAL;
        engine->rules[i].severity = BH_IND_SEVERITY_NORMAL;
        engine->rules[i].last_value = 0x7fffffff;
    }
    return BH_IND_STATUS_OK;
}

static void ind_update_anomaly(bh_ind_alarm_rule_t *rule,
                               int32_t observed,
                               uint64_t timestamp,
                               bh_ind_anomaly_sample_t *statistics,
                               bool *condition,
                               bh_ind_reason_t *reason) {
    if (!condition || !reason)
        return;
    *condition = false;
    *reason = BH_IND_REASON_NONE;
    if (statistics)
        ind_zero(statistics, sizeof(*statistics));

    uint32_t index = rule->history_next;
    if (rule->history_count < BH_IND_HISTORY_CAPACITY) {
        rule->history[rule->history_count] = observed;
        rule->history_count++;
        rule->history_next = rule->history_count % BH_IND_HISTORY_CAPACITY;
    } else {
        rule->rolling_sum -= rule->history[index];
        rule->rolling_square_sum -=
            (int64_t)rule->history[index] * rule->history[index];
        rule->history[index] = observed;
        rule->history_next = (index + 1U) % BH_IND_HISTORY_CAPACITY;
    }

    int64_t sum = 0;
    int64_t square_sum = 0;
    for (uint32_t i = 0U; i < rule->history_count; ++i) {
        int64_t value = rule->history[i];
        sum += value;
        square_sum += value * value;
    }
    rule->rolling_sum = sum;
    rule->rolling_square_sum = square_sum;
    int64_t mean = rule->history_count != 0U
                       ? ind_div_i64(sum * 1000U, (int64_t)rule->history_count)
                       : 0;
    int64_t variance = 0;
    if (rule->history_count > 1U) {
        int64_t mean_raw = ind_div_i64(sum, (int64_t)rule->history_count);
        variance = 0;
        for (uint32_t i = 0U; i < rule->history_count; ++i) {
            int64_t delta = (int64_t)rule->history[i] - mean_raw;
            variance += delta * delta;
        }
        variance = ind_div_i64(variance * 1000U,
                               (int64_t)(rule->history_count - 1U));
    }
    if (statistics) {
        statistics->rolling_mean_milli =
            mean > INT32_MAX ? INT32_MAX : mean < INT32_MIN ? INT32_MIN : (int32_t)mean;
        statistics->rolling_variance_milli =
            variance > INT32_MAX ? INT32_MAX : (int32_t)variance;
    }

    if ((rule->config.anomaly_flags & BH_IND_ANOMALY_EWMA) != 0U) {
        if (rule->history_count == 1U) {
            rule->ewma_milli = observed * 1000;
        } else {
            uint32_t alpha = rule->config.ewma_alpha_milli;
            if (alpha == 0U)
                alpha = 100U;
            int64_t observed_milli = (int64_t)observed * 1000;
            int64_t ewma = ind_div_i64(
                (int64_t)alpha * observed_milli +
                    (int64_t)(1000U - alpha) * rule->ewma_milli,
                1000);
            rule->ewma_milli =
                ewma > INT32_MAX ? INT32_MAX : ewma < INT32_MIN ? INT32_MIN : (int32_t)ewma;
        }
        if (statistics)
            statistics->ewma_milli = rule->ewma_milli;
        int64_t delta = ind_abs_i64((int64_t)observed * 1000 - rule->ewma_milli);
        if (delta > (int64_t)rule->config.ewma_deviation_limit * 1000) {
            *condition = true;
            *reason = BH_IND_REASON_SUSTAINED_DEVIATION;
        }
    }

    if ((rule->config.anomaly_flags & BH_IND_ANOMALY_ROC) != 0U &&
        rule->last_evaluation_ns != 0U &&
        timestamp > rule->last_evaluation_ns &&
        rule->last_value != 0x7fffffff) {
        int64_t delta = (int64_t)observed - rule->last_value;
        int64_t dt_ns = (int64_t)(timestamp - rule->last_evaluation_ns);
        int64_t rate = dt_ns != 0U
                           ? ind_div_i64(delta * INT64_C(1000000000), dt_ns)
                           : 0;
        int64_t rate_milli = rate > INT32_MAX ? INT32_MAX : rate < INT32_MIN ? INT32_MIN : rate;
        if (statistics)
            statistics->observed_rate_milli_per_s = (int32_t)rate_milli;
        if (ind_abs_i64(rate_milli) >
            (int64_t)rule->config.rate_limit_milli_per_s) {
            *condition = true;
            *reason = BH_IND_REASON_RATE_OF_CHANGE;
        }
    }

    if ((rule->config.anomaly_flags & BH_IND_ANOMALY_SUSTAINED) != 0U &&
        rule->history_count >= rule->config.sustained_samples) {
        int64_t mean_raw = ind_div_i64(sum, (int64_t)rule->history_count);
        if (ind_abs_i64((int64_t)observed - mean_raw) >
            rule->config.sustained_deviation_limit) {
            rule->sustained_count++;
            if (rule->sustained_count >= rule->config.sustained_samples) {
                *condition = true;
                *reason = BH_IND_REASON_SUSTAINED_DEVIATION;
            }
        } else {
            rule->sustained_count = 0U;
        }
    }

    if ((rule->config.anomaly_flags & BH_IND_ANOMALY_STUCK) != 0U) {
        if (rule->last_value != 0x7fffffff &&
            ind_abs_i64((int64_t)observed - rule->last_value) <=
                rule->config.stuck_limit)
            rule->stuck_count++;
        else
            rule->stuck_count = 0U;
        if (statistics)
            statistics->stuck =
                rule->stuck_count >= rule->config.stuck_consecutive_limit;
        if (rule->stuck_count >= rule->config.stuck_consecutive_limit) {
            *condition = true;
            *reason = BH_IND_REASON_SENSOR_STUCK;
        }
    }

    rule->last_value = observed;
}

static bh_ind_status_t ind_evaluate_rule(bh_ind_alarm_engine_t *engine,
                                         bh_ind_alarm_journal_t *journal,
                                         bh_ind_alarm_rule_t *rule,
                                         int32_t observed,
                                         uint32_t quality,
                                         uint64_t timestamp,
                                         bh_ind_anomaly_sample_t *statistics) {
    if (!engine || !rule)
        return BH_IND_STATUS_INVALID_ARGUMENT;
    if (!rule->config.enabled)
        return BH_IND_STATUS_NO_CHANGE;

    engine->evaluation_count++;
    bool valid = true;
    bh_ind_reason_t invalid_reason = BH_IND_REASON_INVALID_QUALITY;
    if (rule->config.require_valid_quality &&
        (quality & rule->config.valid_quality_mask) !=
            rule->config.valid_quality_mask)
        valid = false;
    if (rule->last_evaluation_ns != 0U && timestamp < rule->last_evaluation_ns) {
        valid = false;
        invalid_reason = BH_IND_REASON_STALE;
    }
    if (!valid) {
        engine->invalid_data_count++;
        ind_change_state(engine, journal, rule, BH_IND_STATE_DATA_INVALID,
                         invalid_reason, observed, quality, timestamp);
        rule->last_evaluation_ns = timestamp;
        return BH_IND_STATUS_OK;
    }

    bool outside = false;
    bh_ind_reason_t reason = BH_IND_REASON_NONE;
    bool threshold_high = observed >= rule->config.high_threshold;
    bool threshold_low = observed <= rule->config.low_threshold;
    if (rule->state == BH_IND_STATE_ACTIVE ||
        rule->state == BH_IND_STATE_ACKNOWLEDGED ||
        rule->state == BH_IND_STATE_RECOVERY_PENDING) {
        int64_t high_recover =
            (int64_t)rule->config.high_threshold -
            (int64_t)rule->config.hysteresis;
        int64_t low_recover =
            (int64_t)rule->config.low_threshold +
            (int64_t)rule->config.hysteresis;
        if (rule->config.low_threshold >= 0 && threshold_high)
            threshold_high = observed > high_recover;
        else if (threshold_high)
            threshold_high = observed > high_recover;
        if (threshold_low)
            threshold_low = observed < low_recover;
    }
    if (threshold_high) {
        outside = true;
        reason = BH_IND_REASON_HIGH_THRESHOLD;
        rule->severity = rule->config.critical_severity;
    } else if (threshold_low) {
        outside = true;
        reason = BH_IND_REASON_LOW_THRESHOLD;
        rule->severity = rule->config.critical_severity;
    } else if (observed > rule->config.low_threshold &&
               observed < rule->config.high_threshold &&
               rule->state == BH_IND_STATE_NORMAL) {
        outside = false;
    }

    bool anomaly = false;
    bh_ind_reason_t anomaly_reason = BH_IND_REASON_NONE;
    ind_update_anomaly(rule, observed, timestamp, statistics,
                       &anomaly, &anomaly_reason);
    if (anomaly && !outside) {
        outside = true;
        reason = anomaly_reason;
        rule->severity = rule->config.warning_severity;
    }

    if (rule->state == BH_IND_STATE_DATA_INVALID) {
        ind_change_state(engine, journal, rule,
                         outside ? BH_IND_STATE_PENDING : BH_IND_STATE_NORMAL,
                         outside ? reason : BH_IND_REASON_CLEAR,
                         observed, quality, timestamp);
        rule->condition_since_ns = timestamp;
    } else if (rule->state == BH_IND_STATE_NORMAL ||
               rule->state == BH_IND_STATE_CLEARED) {
        if (outside) {
            rule->severity = reason == BH_IND_REASON_HIGH_THRESHOLD ||
                                     reason == BH_IND_REASON_LOW_THRESHOLD
                                 ? rule->config.critical_severity
                                 : rule->config.warning_severity;
            ind_change_state(engine, journal, rule, BH_IND_STATE_PENDING,
                             reason, observed, quality, timestamp);
            rule->condition_since_ns = timestamp;
        }
    } else if (rule->state == BH_IND_STATE_PENDING) {
        if (!outside) {
            ind_change_state(engine, journal, rule, BH_IND_STATE_NORMAL,
                             BH_IND_REASON_HYSTERESIS,
                             observed, quality, timestamp);
        } else if (ind_elapsed(timestamp, rule->condition_since_ns) >=
                   rule->config.activation_debounce_ns) {
            ind_change_state(engine, journal, rule, BH_IND_STATE_ACTIVE,
                             BH_IND_REASON_ACTIVATION_DEBOUNCE,
                             observed, quality, timestamp);
            rule->active_duration_ns = 0U;
            rule->sequence_activation++;
            rule->had_activation = true;
        }
    } else if (rule->state == BH_IND_STATE_ACTIVE ||
               rule->state == BH_IND_STATE_ACKNOWLEDGED ||
               rule->state == BH_IND_STATE_RECOVERY_PENDING) {
        if (outside) {
            rule->recovery_since_ns = 0U;
            if (rule->state == BH_IND_STATE_RECOVERY_PENDING)
                ind_change_state(engine, journal, rule,
                                 rule->acknowledged ? BH_IND_STATE_ACKNOWLEDGED
                                                    : BH_IND_STATE_ACTIVE,
                                 reason, observed, quality, timestamp);
        } else {
            int64_t active_start = rule->active_duration_ns;
            (void)active_start;
            if (rule->state != BH_IND_STATE_RECOVERY_PENDING) {
                ind_change_state(engine, journal, rule,
                                 BH_IND_STATE_RECOVERY_PENDING,
                                 BH_IND_REASON_HYSTERESIS,
                                 observed, quality, timestamp);
                rule->recovery_since_ns = timestamp;
            }
            bool min_met =
                rule->active_since_ns != 0U &&
                ind_elapsed(timestamp, rule->active_since_ns) >=
                rule->config.minimum_active_ns;
            bool recovery_elapsed =
                ind_elapsed(timestamp, rule->recovery_since_ns) >=
                rule->config.recovery_debounce_ns;
            if (recovery_elapsed && min_met &&
                (!rule->config.latched || rule->acknowledged)) {
                ind_change_state(engine, journal, rule,
                                 BH_IND_STATE_CLEARED,
                                 BH_IND_REASON_CLEAR,
                                 observed, quality, timestamp);
                rule->acknowledged = false;
            }
        }
    }

    rule->last_evaluation_ns = timestamp;
    return BH_IND_STATUS_OK;
}

bh_ind_status_t bh_ind_alarm_evaluate(bh_ind_alarm_engine_t *engine,
                                      bh_ind_alarm_journal_t *journal,
                                      uint16_t rule_id,
                                      int32_t observed_value,
                                      uint32_t quality,
                                      uint64_t timestamp_ns,
                                      bh_ind_anomaly_sample_t *statistics) {
    bh_ind_alarm_rule_t *rule = NULL;
    bh_ind_status_t status = ind_find_rule(engine, rule_id, &rule);
    if (status != BH_IND_STATUS_OK)
        return status;
    return ind_evaluate_rule(engine, journal, rule, observed_value,
                             quality, timestamp_ns, statistics);
}

bh_ind_status_t bh_ind_alarm_evaluate_all(bh_ind_alarm_engine_t *engine,
                                          bh_ind_alarm_journal_t *journal,
                                          uint16_t equipment_id,
                                          uint16_t measurement_id,
                                          int32_t observed_value,
                                          uint32_t quality,
                                          uint64_t timestamp_ns,
                                          bh_ind_anomaly_sample_t *statistics) {
    if (!engine)
        return BH_IND_STATUS_INVALID_ARGUMENT;
    uint32_t matched = 0U;
    bh_ind_status_t first = BH_IND_STATUS_NOT_FOUND;
    for (uint32_t i = 0U; i < engine->rule_count; ++i) {
        bh_ind_alarm_rule_t *rule = &engine->rules[i];
        if (!rule->config.enabled ||
            rule->config.equipment_id != equipment_id ||
            rule->config.measurement_id != measurement_id)
            continue;
        matched++;
        bh_ind_status_t status =
            ind_evaluate_rule(engine, journal, rule, observed_value,
                              quality, timestamp_ns, statistics);
        if (first == BH_IND_STATUS_NOT_FOUND)
            first = status;
    }
    return matched == 0U ? BH_IND_STATUS_NOT_FOUND : first;
}

bh_ind_status_t bh_ind_alarm_acknowledge(bh_ind_alarm_engine_t *engine,
                                         bh_ind_alarm_journal_t *journal,
                                         uint16_t rule_id,
                                         uint64_t timestamp_ns) {
    bh_ind_alarm_rule_t *rule = NULL;
    bh_ind_status_t status = ind_find_rule(engine, rule_id, &rule);
    if (status != BH_IND_STATUS_OK)
        return status;
    if (rule->acknowledged)
        return BH_IND_STATUS_NO_CHANGE;
    if (rule->state != BH_IND_STATE_ACTIVE &&
        rule->state != BH_IND_STATE_RECOVERY_PENDING &&
        rule->state != BH_IND_STATE_ACKNOWLEDGED)
        return BH_IND_STATUS_NO_CHANGE;
    rule->acknowledged = true;
    rule->sequence_acknowledgement++;
    ind_change_state(engine, journal, rule, BH_IND_STATE_ACKNOWLEDGED,
                     BH_IND_REASON_ACKNOWLEDGED, rule->last_value,
                     rule->config.valid_quality_mask, timestamp_ns);
    return BH_IND_STATUS_OK;
}

bh_ind_status_t bh_ind_alarm_clear_latched(bh_ind_alarm_engine_t *engine,
                                           bh_ind_alarm_journal_t *journal,
                                           uint16_t rule_id,
                                           uint64_t timestamp_ns) {
    bh_ind_alarm_rule_t *rule = NULL;
    bh_ind_status_t status = ind_find_rule(engine, rule_id, &rule);
    if (status != BH_IND_STATUS_OK)
        return status;
    if (!rule->config.latched)
        return BH_IND_STATUS_NO_CHANGE;
    if (!rule->acknowledged ||
        (rule->state != BH_IND_STATE_ACKNOWLEDGED &&
         rule->state != BH_IND_STATE_RECOVERY_PENDING))
        return BH_IND_STATUS_NO_CHANGE;
    ind_change_state(engine, journal, rule, BH_IND_STATE_CLEARED,
                     BH_IND_REASON_CLEAR, rule->last_value,
                     rule->config.valid_quality_mask, timestamp_ns);
    rule->acknowledged = false;
    return BH_IND_STATUS_OK;
}

bh_ind_status_t bh_ind_alarm_reset(bh_ind_alarm_engine_t *engine,
                                   bh_ind_alarm_journal_t *journal,
                                   uint64_t timestamp_ns) {
    if (!engine)
        return BH_IND_STATUS_INVALID_ARGUMENT;
    bh_ind_alarm_rule_config_t configs[BH_IND_MAX_RULES];
    uint32_t count = engine->rule_count;
    for (uint32_t i = 0U; i < count; ++i)
        configs[i] = engine->rules[i].config;
    bh_ind_status_t status = bh_ind_alarm_engine_init(engine, configs, count);
    if (status != BH_IND_STATUS_OK)
        return status;
    if (journal)
        bh_ind_alarm_journal_init(journal);
    (void)timestamp_ns;
    return BH_IND_STATUS_OK;
}

const char *bh_ind_alarm_state_name(bh_ind_state_t state) {
    switch (state) {
        case BH_IND_STATE_NORMAL: return "NORMAL";
        case BH_IND_STATE_PENDING: return "PENDING";
        case BH_IND_STATE_ACTIVE: return "ACTIVE";
        case BH_IND_STATE_ACKNOWLEDGED: return "ACKNOWLEDGED";
        case BH_IND_STATE_RECOVERY_PENDING: return "RECOVERY_PENDING";
        case BH_IND_STATE_CLEARED: return "CLEARED";
        case BH_IND_STATE_DATA_INVALID: return "DATA_INVALID";
        default: return "UNKNOWN";
    }
}

const char *bh_ind_alarm_reason_name(bh_ind_reason_t reason) {
    switch (reason) {
        case BH_IND_REASON_NONE: return "NONE";
        case BH_IND_REASON_HIGH_THRESHOLD: return "HIGH_THRESHOLD";
        case BH_IND_REASON_LOW_THRESHOLD: return "LOW_THRESHOLD";
        case BH_IND_REASON_HYSTERESIS: return "HYSTERESIS";
        case BH_IND_REASON_ACTIVATION_DEBOUNCE: return "ACTIVATION_DEBOUNCE";
        case BH_IND_REASON_RECOVERY_DEBOUNCE: return "RECOVERY_DEBOUNCE";
        case BH_IND_REASON_MIN_DURATION: return "MIN_DURATION";
        case BH_IND_REASON_INVALID_QUALITY: return "INVALID_QUALITY";
        case BH_IND_REASON_STALE: return "STALE";
        case BH_IND_REASON_RATE_OF_CHANGE: return "RATE_OF_CHANGE";
        case BH_IND_REASON_SUSTAINED_DEVIATION: return "SUSTAINED_DEVIATION";
        case BH_IND_REASON_SENSOR_STUCK: return "SENSOR_STUCK";
        case BH_IND_REASON_ACKNOWLEDGED: return "ACKNOWLEDGED";
        case BH_IND_REASON_CLEAR: return "CLEAR";
        case BH_IND_REASON_RESET: return "RESET";
        default: return "UNKNOWN";
    }
}

const char *bh_ind_alarm_severity_name(bh_ind_severity_t severity) {
    switch (severity) {
        case BH_IND_SEVERITY_NORMAL: return "NORMAL";
        case BH_IND_SEVERITY_WARNING: return "WARNING";
        case BH_IND_SEVERITY_CRITICAL: return "CRITICAL";
        default: return "UNKNOWN";
    }
}
