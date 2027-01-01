#include "bharat/stacks/modbus/industrial_alarm.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define VALID_QUALITY 0x0001U

static bh_ind_alarm_rule_config_t threshold_rule(void) {
    bh_ind_alarm_rule_config_t rule = {
        .rule_id = 101U,
        .equipment_id = 25U,
        .measurement_id = 1U,
        .enabled = true,
        .latched = false,
        .require_valid_quality = true,
        .warning_severity = BH_IND_SEVERITY_WARNING,
        .critical_severity = BH_IND_SEVERITY_CRITICAL,
        .low_threshold = 2200,
        .high_threshold = 2400,
        .hysteresis = 20U,
        .activation_debounce_ns = 100U,
        .recovery_debounce_ns = 200U,
        .minimum_active_ns = 50U,
        .evaluation_interval_ns = 10U,
        .valid_quality_mask = VALID_QUALITY,
    };
    return rule;
}

static void test_threshold_hysteresis_debounce(void) {
    bh_ind_alarm_engine_t engine;
    bh_ind_alarm_journal_t journal;
    bh_ind_alarm_rule_config_t rule = threshold_rule();
    bh_ind_alarm_journal_init(&journal);
    assert(bh_ind_alarm_engine_init(&engine, &rule, 1U) == BH_IND_STATUS_OK);

    bh_ind_anomaly_sample_t stats;
    assert(bh_ind_alarm_evaluate(&engine, &journal, 101U, 2400,
                                 VALID_QUALITY, 100U, &stats) == BH_IND_STATUS_OK);
    assert(engine.rules[0].state == BH_IND_STATE_PENDING);
    assert(bh_ind_alarm_evaluate(&engine, &journal, 101U, 2399,
                                 VALID_QUALITY, 199U, &stats) == BH_IND_STATUS_OK);
    assert(engine.rules[0].state == BH_IND_STATE_NORMAL);

    assert(bh_ind_alarm_evaluate(&engine, &journal, 101U, 2401,
                                 VALID_QUALITY, 300U, &stats) == BH_IND_STATUS_OK);
    assert(engine.rules[0].state == BH_IND_STATE_PENDING);
    assert(bh_ind_alarm_evaluate(&engine, &journal, 2401U, 2401,
                                 VALID_QUALITY, 399U, &stats) ==
           BH_IND_STATUS_NOT_FOUND);
    assert(bh_ind_alarm_evaluate(&engine, &journal, 101U, 2401,
                                 VALID_QUALITY, 400U, &stats) == BH_IND_STATUS_OK);
    assert(engine.rules[0].state == BH_IND_STATE_ACTIVE);

    assert(bh_ind_alarm_evaluate(&engine, &journal, 101U, 2390,
                                 VALID_QUALITY, 450U, &stats) == BH_IND_STATUS_OK);
    assert(engine.rules[0].state == BH_IND_STATE_RECOVERY_PENDING);
    assert(bh_ind_alarm_evaluate(&engine, &journal, 101U, 2390,
                                 VALID_QUALITY, 649U, &stats) == BH_IND_STATUS_OK);
    assert(engine.rules[0].state == BH_IND_STATE_RECOVERY_PENDING);
    assert(bh_ind_alarm_evaluate(&engine, &journal, 101U, 2390,
                                 VALID_QUALITY, 650U, &stats) == BH_IND_STATUS_OK);
    assert(engine.rules[0].state == BH_IND_STATE_CLEARED);

    bh_ind_alarm_event_t event;
    assert(bh_ind_alarm_journal_count(&journal) > 0U);
    assert(bh_ind_alarm_journal_get(&journal, 0U, &event));
    assert(event.rule_id == 101U);
}

static void test_acknowledgement_and_latch(void) {
    bh_ind_alarm_engine_t engine;
    bh_ind_alarm_journal_t journal;
    bh_ind_alarm_rule_config_t rule = threshold_rule();
    rule.latched = true;
    bh_ind_alarm_journal_init(&journal);
    assert(bh_ind_alarm_engine_init(&engine, &rule, 1U) == BH_IND_STATUS_OK);

    assert(bh_ind_alarm_evaluate(&engine, &journal, 101U, 2500,
                                 VALID_QUALITY, 100U, NULL) == BH_IND_STATUS_OK);
    assert(bh_ind_alarm_evaluate(&engine, &journal, 101U, 2500,
                                 VALID_QUALITY, 200U, NULL) == BH_IND_STATUS_OK);
    assert(engine.rules[0].state == BH_IND_STATE_ACTIVE);
    assert(bh_ind_alarm_acknowledge(&engine, &journal, 101U, 210U) ==
           BH_IND_STATUS_OK);
    assert(engine.rules[0].state == BH_IND_STATE_ACKNOWLEDGED);
    assert(bh_ind_alarm_acknowledge(&engine, &journal, 101U, 220U) ==
           BH_IND_STATUS_NO_CHANGE);

    assert(bh_ind_alarm_evaluate(&engine, &journal, 101U, 2300,
                                 VALID_QUALITY, 500U, NULL) == BH_IND_STATUS_OK);
    assert(engine.rules[0].state == BH_IND_STATE_RECOVERY_PENDING);
    assert(bh_ind_alarm_evaluate(&engine, &journal, 101U, 2300,
                                 VALID_QUALITY, 700U, NULL) == BH_IND_STATUS_OK);
    assert(engine.rules[0].state == BH_IND_STATE_CLEARED);
}

static void test_invalid_config_and_data(void) {
    bh_ind_alarm_engine_t engine;
    bh_ind_alarm_journal_t journal;
    bh_ind_alarm_rule_config_t rule = threshold_rule();
    bh_ind_alarm_rule_config_t bad = rule;
    bad.low_threshold = 3000;
    assert(bh_ind_alarm_engine_init(&engine, &bad, 1U) ==
           BH_IND_STATUS_INVALID_CONFIG);

    bh_ind_alarm_journal_init(&journal);
    assert(bh_ind_alarm_engine_init(&engine, &rule, 1U) == BH_IND_STATUS_OK);
    assert(bh_ind_alarm_evaluate(&engine, &journal, 101U, 2300,
                                 0U, 100U, NULL) == BH_IND_STATUS_OK);
    assert(engine.rules[0].state == BH_IND_STATE_DATA_INVALID);
    assert(engine.invalid_data_count == 1U);
    assert(bh_ind_alarm_evaluate(&engine, &journal, 101U, 2300,
                                 VALID_QUALITY, 50U, NULL) == BH_IND_STATUS_OK);
    assert(engine.rules[0].state == BH_IND_STATE_DATA_INVALID);
    assert(bh_ind_alarm_evaluate(&engine, &journal, 101U, 2300,
                                 VALID_QUALITY, 200U, NULL) == BH_IND_STATUS_OK);
    assert(engine.rules[0].state == BH_IND_STATE_NORMAL);
}

static void test_anomaly_and_journal(void) {
    bh_ind_alarm_engine_t engine;
    bh_ind_alarm_journal_t journal;
    bh_ind_alarm_rule_config_t rule = threshold_rule();
    rule.high_threshold = 100000;
    rule.low_threshold = -100000;
    rule.activation_debounce_ns = 0U;
    rule.recovery_debounce_ns = 0U;
    rule.minimum_active_ns = 0U;
    rule.anomaly_flags = BH_IND_ANOMALY_STUCK;
    rule.stuck_limit = 0;
    rule.stuck_consecutive_limit = 3U;
    bh_ind_alarm_journal_init(&journal);
    assert(bh_ind_alarm_engine_init(&engine, &rule, 1U) == BH_IND_STATUS_OK);
    bh_ind_anomaly_sample_t stats;
    for (uint32_t i = 0U; i < 5U; ++i)
        assert(bh_ind_alarm_evaluate(&engine, &journal, 101U, 500,
                                     VALID_QUALITY, 1000U + i * 10U,
                                     &stats) == BH_IND_STATUS_OK);
    assert(stats.stuck);
    assert(engine.rules[0].state == BH_IND_STATE_ACTIVE);

    bh_ind_alarm_journal_init(&journal);
    engine.rules[0].config.anomaly_flags = BH_IND_ANOMALY_NONE;
    for (uint32_t i = 0U; i < 100U; ++i) {
        int32_t value = (i & 1U) != 0U ? 0 : 100001;
        assert(bh_ind_alarm_evaluate(&engine, &journal, 101U, value,
                                     VALID_QUALITY, 10000U + i * 10U,
                                     &stats) == BH_IND_STATUS_OK);
    }
    assert(bh_ind_alarm_journal_count(&journal) == BH_IND_EVENT_CAPACITY);
    assert(journal.dropped > 0U);
    bh_ind_alarm_event_t newest;
    assert(bh_ind_alarm_journal_get(&journal,
                                    bh_ind_alarm_journal_count(&journal) - 1U,
                                    &newest));
}

static void test_sequence_boundary(void) {
    bh_ind_alarm_engine_t engine;
    bh_ind_alarm_journal_t journal;
    bh_ind_alarm_rule_config_t rule = threshold_rule();
    bh_ind_alarm_journal_init(&journal);
    assert(bh_ind_alarm_engine_init(&engine, &rule, 1U) == BH_IND_STATUS_OK);
    journal.next_sequence = UINT64_MAX;
    assert(bh_ind_alarm_evaluate(&engine, &journal, 101U, 2500,
                                 VALID_QUALITY, 100U, NULL) == BH_IND_STATUS_OK);
    bh_ind_alarm_event_t event;
    assert(bh_ind_alarm_journal_get(&journal, 0U, &event));
    assert(journal.next_sequence == 1U);
    assert(journal.sequence_wrapped == 1U);
    assert(event.sequence == UINT64_MAX);
}

static void test_fixed_repeated_iterations(void) {
    bh_ind_alarm_engine_t engine;
    bh_ind_alarm_journal_t journal;
    bh_ind_alarm_rule_config_t rule = threshold_rule();
    bh_ind_alarm_journal_init(&journal);
    assert(bh_ind_alarm_engine_init(&engine, &rule, 1U) == BH_IND_STATUS_OK);
    for (uint32_t i = 0U; i < 10000U; ++i) {
        int32_t value =
            (i % 400U < 200U) ? 2300 : (i % 400U < 300U) ? 2405 : 2205;
        assert(bh_ind_alarm_evaluate(&engine, &journal, 101U, value,
                                     VALID_QUALITY, 1000U + i * 10U,
                                     NULL) == BH_IND_STATUS_OK);
    }
    assert(engine.evaluation_count == 10000U);
    assert(bh_ind_alarm_journal_count(&journal) <= BH_IND_EVENT_CAPACITY);
}

int main(void) {
    test_threshold_hysteresis_debounce();
    test_acknowledgement_and_latch();
    test_invalid_config_and_data();
    test_anomaly_and_journal();
    test_sequence_boundary();
    test_fixed_repeated_iterations();
    puts("industrial alarm host tests: PASS");
    return 0;
}
