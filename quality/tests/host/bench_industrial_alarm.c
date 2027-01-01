#define _POSIX_C_SOURCE 200809L
#include "bharat/stacks/modbus/industrial_alarm.h"

#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

static uint64_t now_ns(void) {
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
        return 0U;
    return (uint64_t)ts.tv_sec * UINT64_C(1000000000) +
           (uint64_t)ts.tv_nsec;
}

static int compare_u64(const void *left, const void *right) {
    uint64_t a = *(const uint64_t *)left;
    uint64_t b = *(const uint64_t *)right;
    return a < b ? -1 : a > b ? 1 : 0;
}

int main(void) {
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
        .high_threshold = 2450,
        .hysteresis = 20U,
        .activation_debounce_ns = 100U,
        .recovery_debounce_ns = 100U,
        .minimum_active_ns = 50U,
        .evaluation_interval_ns = 10U,
        .valid_quality_mask = 1U,
        .anomaly_flags = BH_IND_ANOMALY_STUCK,
        .stuck_limit = 1,
        .stuck_consecutive_limit = 3U,
    };
    bh_ind_alarm_engine_t engine;
    bh_ind_alarm_journal_t journal;
    bh_ind_alarm_journal_init(&journal);
    if (bh_ind_alarm_engine_init(&engine, &rule, 1U) != BH_IND_STATUS_OK)
        return 1;

    enum { ITERATIONS = 100000 };
    uint64_t *samples = calloc(ITERATIONS, sizeof(*samples));
    if (!samples)
        return 1;
    for (uint32_t i = 0U; i < 1000U; ++i)
        bh_ind_alarm_evaluate(&engine, &journal, 101U, 2310,
                              1U, 1000U + i * 10U, NULL);

    for (uint32_t i = 0U; i < ITERATIONS; ++i) {
        int32_t value = (i & 1U) != 0U ? 2310 : 2311;
        uint64_t start = now_ns();
        if (bh_ind_alarm_evaluate(&engine, &journal, 101U, value,
                                  1U, 100000U + i * 10U, NULL) !=
            BH_IND_STATUS_OK) {
            free(samples);
            return 1;
        }
        uint64_t finish = now_ns();
        samples[i] = finish - start;
    }
    qsort(samples, ITERATIONS, sizeof(*samples), compare_u64);
    uint64_t median = samples[ITERATIONS / 2U];
    uint64_t p95 = samples[(uint64_t)(ITERATIONS - 1U) * 95U / 100U];
    uint64_t p99 = samples[(uint64_t)(ITERATIONS - 1U) * 99U / 100U];

    printf("BH_IND_BENCH_ITERATIONS=%u\n", ITERATIONS);
    printf("BH_IND_BENCH_MEDIAN_NS=%" PRIu64 "\n", median);
    printf("BH_IND_BENCH_P95_NS=%" PRIu64 "\n", p95);
    printf("BH_IND_BENCH_P99_NS=%" PRIu64 "\n", p99);
    printf("BH_IND_RULE_BYTES=%zu\n", sizeof(bh_ind_alarm_rule_t));
    printf("BH_IND_ENGINE_BYTES=%zu\n", sizeof(bh_ind_alarm_engine_t));
    printf("BH_IND_JOURNAL_BYTES=%zu\n", sizeof(bh_ind_alarm_journal_t));
    free(samples);
    return 0;
}
