#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "bharat/stacks/modbus/energy_monitor.h"
#include "bharat/stacks/modbus/industrial_alarm.h"
#include "bharat/stacks/modbus/polling.h"
#include "energy_link.h"
#include "energy_log.h"
#include "energy_native_transport.h"
#include "ipc_user.h"
#include "machine_link.h"

/* Native energy logger.
 *
 * It polls the simulated meter through the portable bh_energy_monitor_t and the
 * portable Modbus RTU codec. The monitor and the meter run in separate native
 * processes and exchange encoded frames over IPC. The history is fixed-size and
 * needs no filesystem. Every PASS line is printed only after the operation was
 * executed and its result checked. */

#define EXPECTED_VOLTAGE_DV 2310u
#define EXPECTED_CURRENT_MA 5000u
#define EXPECTED_ACTIVE_W 1131u
#define EXPECTED_APPARENT_VA 1155u
#define EXPECTED_PF_CENTI 98u
#define EXPECTED_FREQ_CHZ 4998u
#define EXPECTED_TEMP_DC 285

#ifndef BH_ENERGY_LOG_POLL_INTERVAL_NS
#define BH_ENERGY_LOG_POLL_INTERVAL_NS 1000000000ULL /* 1 s */
#endif
#ifndef BH_ENERGY_LOG_RECOVERY_INTERVAL_NS
#define BH_ENERGY_LOG_RECOVERY_INTERVAL_NS BH_ENERGY_LOG_POLL_INTERVAL_NS
#endif
#define LOG_STALE_TIMEOUT_NS 300000000ULL  /* 300 ms */
#ifndef BH_ENERGY_LOG_TIMEOUT_NS
#define BH_ENERGY_LOG_TIMEOUT_NS 200000000ULL /* 200 ms */
#endif
#define LOG_TIMEOUT_NS       BH_ENERGY_LOG_TIMEOUT_NS
#define LOG_HISTORY_ROUNDS   12u

typedef enum {
    LOG_PHASE_NORMAL = 0,
    LOG_PHASE_CRC_FAILURE,
    LOG_PHASE_DISCONNECTED,
    LOG_PHASE_RECONNECTING,
    LOG_PHASE_RECOVERING,
    LOG_PHASE_DELAYED,
    LOG_PHASE_COLLECTING,
    LOG_PHASE_QUALIFIED
} log_phase_t;

static uint64_t now_ns(void) { return bh_machine_now(); }

static void sleep_ms(uint64_t ms) {
    if (ms == 0U) return;
    if (ms > UINT32_MAX) ms = UINT32_MAX;
    (void)bh_syscall(SYSCALL_SCHED_SLEEP, (long)ms, 0, 0, 0, 0, 0);
}

static void sleep_until_ns(uint64_t deadline_ns) {
    for (;;) {
        const uint64_t now = now_ns();
        if (now >= deadline_ns) return;
        const uint64_t remaining_ns = deadline_ns - now;
        uint64_t remaining_ms = remaining_ns / 1000000ULL;
        if ((remaining_ns % 1000000ULL) != 0U) remaining_ms++;
        if (remaining_ms > UINT32_MAX) remaining_ms = UINT32_MAX;
        sleep_ms(remaining_ms);
    }
}

static uint64_t saturating_add_u64(uint64_t a, uint64_t b) {
    return a > UINT64_MAX - b ? UINT64_MAX : a + b;
}

static uint64_t saturating_multiply_u64(uint64_t a, uint64_t b) {
    return b != 0U && a > UINT64_MAX / b ? UINT64_MAX : a * b;
}

static void saturating_increment_u64(uint64_t *value) {
    if (*value != UINT64_MAX) (*value)++;
}

static const char *health_state_name(bh_energy_health_state_t state) {
    switch (state) {
        case BH_ENERGY_HEALTH_INITIALIZING: return "INITIALIZING";
        case BH_ENERGY_HEALTH_HEALTHY: return "HEALTHY";
        case BH_ENERGY_HEALTH_DEGRADED: return "DEGRADED";
        case BH_ENERGY_HEALTH_OFFLINE: return "OFFLINE";
        case BH_ENERGY_HEALTH_RECOVERING: return "RECOVERING";
        default: return "UNKNOWN";
    }
}

static size_t text_len(const char *text) {
    size_t len = 0;
    while (text && text[len]) len++;
    return len;
}

static void log_text(const char *text) {
    (void)bh_syscall(SYSCALL_WRITE, 1, (long)(uintptr_t)text, text_len(text), 0, 0, 0);
}

static void log_u64(const char *label, uint64_t value) {
    char line[96];
    size_t at = 0;
    for (size_t i = 0; label[i] != 0 && at + 1U < sizeof(line); ++i) line[at++] = label[i];
    char digits[20];
    size_t count = 0;
    do {
        digits[count++] = (char)('0' + (value % 10U));
        value /= 10U;
    } while (value != 0U && count < sizeof(digits));
    while (count > 0U && at + 1U < sizeof(line)) line[at++] = digits[--count];
    if (at + 1U < sizeof(line)) line[at++] = '\n';
    (void)bh_syscall(SYSCALL_WRITE, 1, (long)(uintptr_t)line, at, 0, 0, 0);
}

static __attribute__((noreturn)) void fail(bh_machine_program_t *self, int32_t step) {
    bh_machine_report(self, BH_BOOTSTRAP_EVENT_FAILED, step);
    bh_process_exit(self->process_cap, step);
}

static bool sample_matches(const bh_energy_sample_t *sample) {
    return sample->valid && !sample->stale &&
           (sample->quality & BH_ENERGY_QUALITY_VALID) != 0U &&
           sample->voltage_dv == EXPECTED_VOLTAGE_DV &&
           sample->current_ma == EXPECTED_CURRENT_MA &&
           sample->active_power_w == EXPECTED_ACTIVE_W &&
           sample->apparent_power_va == EXPECTED_APPARENT_VA &&
           sample->power_factor_centi == EXPECTED_PF_CENTI &&
           sample->frequency_chz == EXPECTED_FREQ_CHZ &&
           sample->temperature_dc == EXPECTED_TEMP_DC &&
           sample->calc_flags == 0U &&
           (sample->status & BH_MODBUS_METER_STATUS_MAINS_OK) != 0U;
}

static void log_sample(const bh_energy_sample_t *sample) {
    log_u64("ENERGY: SAMPLE voltage_dv=", sample->voltage_dv);
    log_u64("ENERGY: SAMPLE current_ma=", sample->current_ma);
    log_u64("ENERGY: SAMPLE active_w=", sample->active_power_w);
    log_u64("ENERGY: SAMPLE apparent_va=", sample->apparent_power_va);
    log_u64("ENERGY: SAMPLE pf_centi=", sample->power_factor_centi);
    log_u64("ENERGY: SAMPLE frequency_chz=", sample->frequency_chz);
    log_u64("ENERGY: SAMPLE temperature_dc=", (uint64_t)(uint16_t)sample->temperature_dc);
    log_u64("ENERGY: SAMPLE quality=", sample->quality);
}

void _start(const bharat_user_startup_t *startup) {
    bh_machine_program_t self = bh_machine_begin(startup);

    uint32_t send_cap = 0U;
    uint32_t recv_cap = 0U;
    uint64_t peer = 0U;
    if (!bh_energy_await_config(&self, &send_cap, &recv_cap, &peer)) fail(&self, 1);

    log_text("ENERGY: NATIVE APPLICATION STARTED\n");
    bh_machine_report(&self, BH_BOOTSTRAP_EVENT_READY, 0);

    bh_energy_native_transport_t transport;
    if (bh_energy_native_transport_init(&transport, send_cap, recv_cap, peer) != 0) fail(&self, 2);

    const bh_energy_monitor_config_t config = {
        .unit_id = 1u,
        .poll_interval_ns = BH_ENERGY_LOG_POLL_INTERVAL_NS,
        .stale_timeout_ns = LOG_STALE_TIMEOUT_NS,
        .timeout_ns = LOG_TIMEOUT_NS,
        .recovery_interval_ns = BH_ENERGY_LOG_RECOVERY_INTERVAL_NS,
    };
    const bh_modbus_rtu_config_t rtu = {
        .baud_rate = 9600u,
        .parity = BH_MODBUS_PARITY_NONE,
        .stop_bits = 1u,
    };
    bh_energy_monitor_t monitor;
    if (config.poll_interval_ns == 0U || config.poll_interval_ns > UINT64_MAX / 3U ||
        bh_energy_monitor_init_ex(&monitor, &config, BH_ENERGY_TRANSPORT_RTU, &rtu,
                                  &transport.transport) != BH_MODBUS_OK) {
        fail(&self, 3);
    }

    bh_ind_alarm_journal_t alarm_journal;
    bh_ind_alarm_engine_t alarm_engine;
    bh_ind_alarm_journal_init(&alarm_journal);
    bh_ind_alarm_rule_config_t alarm_rule = {
        .rule_id = 101U,
        .equipment_id = BH_ENERGY_ID_METER_SIMULATOR,
        .measurement_id = 1U,
        .enabled = true,
        .latched = true,
        .require_valid_quality = true,
        .warning_severity = BH_IND_SEVERITY_WARNING,
        .critical_severity = BH_IND_SEVERITY_CRITICAL,
        .low_threshold = 2200,
        .high_threshold = 2450,
        .hysteresis = 20U,
        .activation_debounce_ns = 100000000ULL,
        .recovery_debounce_ns = 100000000ULL,
        .minimum_active_ns = 50000000ULL,
        .evaluation_interval_ns = 100000000ULL,
        .valid_quality_mask = BH_ENERGY_QUALITY_VALID,
        .anomaly_flags = BH_IND_ANOMALY_STUCK,
        .stuck_limit = 1,
        .stuck_consecutive_limit = 3U,
    };
    if (bh_ind_alarm_engine_init(&alarm_engine, &alarm_rule, 1U) != BH_IND_STATUS_OK) {
        fail(&self, 18);
    }
    log_text("BH_IND_ALARM_ENGINE_READY\n");

    /* 1. One real encoded request and response, then check every measurement. */
    bh_energy_sample_t sample = {0};
    const uint64_t transaction_started_ns = now_ns();
    const bh_modbus_status_t first_status = bh_energy_monitor_poll(&monitor, &sample);
    const uint64_t transaction_elapsed_ns = now_ns() - transaction_started_ns;
    if (first_status != BH_MODBUS_OK || !sample_matches(&sample) ||
        monitor.successful_polls != 1U || monitor.sequence != 1U) {
        fail(&self, 4);
    }
    log_text("ENERGY: MODBUS TRANSACTION PASS\n");
    log_text("ENERGY: MEASUREMENT PASS\n");
    bh_ind_anomaly_sample_t alarm_stats = {0};
    if (bh_ind_alarm_evaluate_all(&alarm_engine, &alarm_journal,
                                  BH_ENERGY_ID_METER_SIMULATOR, 1U,
                                  sample.voltage_dv, sample.quality,
                                  sample.timestamp_ns, &alarm_stats) != BH_IND_STATUS_OK ||
        alarm_engine.rules[0].state != BH_IND_STATE_NORMAL) {
        fail(&self, 18);
    }
    log_u64("ENERGY: FIRST_SAMPLE_NS ", sample.timestamp_ns);
    log_u64("ENERGY: TRANSACTION_LATENCY_NS ", transaction_elapsed_ns);
    log_sample(&sample);

    /* 2. The receive-only capability must not be usable as a send capability. */
    bh_energy_ipc_msg_t probe = {.kind = BH_ENERGY_IPC_CONTROL, .len = 1U};
    if (ipc_endpoint_send(recv_cap, &probe, sizeof(probe), 0U, 0U, 0U) == 0) fail(&self, 5);
    log_text("ENERGY: ISOLATION PASS\n");

    /* 3. A corrupted Modbus CRC must be rejected, not accepted as a sample. */
    const uint64_t sequence_before_crc = monitor.sequence;
    const uint64_t errors_before_crc = monitor.connection_errors;
    if (bh_energy_native_transport_set_fault(&transport, BH_ENERGY_FAULT_BAD_CRC) != 0) fail(&self, 6);
    const bh_modbus_status_t crc_status = bh_energy_monitor_poll(&monitor, &sample);
    if (bh_energy_native_transport_set_fault(&transport, BH_ENERGY_FAULT_NONE) != 0) fail(&self, 6);
    if (crc_status != BH_MODBUS_ERR_BAD_CRC || monitor.sequence != sequence_before_crc ||
        monitor.connection_errors <= errors_before_crc || sample.valid) {
        fail(&self, 6);
    }
    log_text("ENERGY: CRC REJECTION PASS\n");

    /* 4. A missing reply must be bounded by the monitor timeout. */
    if (bh_energy_native_transport_set_fault(&transport, BH_ENERGY_FAULT_DROP_REPLY) != 0) fail(&self, 7);
    const uint64_t started_ns = now_ns();
    const bh_modbus_status_t timeout_status = bh_energy_monitor_poll(&monitor, &sample);
    const uint64_t timeout_elapsed_ns = now_ns() - started_ns;
    if (bh_energy_native_transport_set_fault(&transport, BH_ENERGY_FAULT_NONE) != 0) fail(&self, 7);
    if (timeout_status != BH_MODBUS_ERR_TIMEOUT ||
        timeout_elapsed_ns < LOG_TIMEOUT_NS ||
        timeout_elapsed_ns > LOG_TIMEOUT_NS + 500000000ULL) {
        fail(&self, 7);
    }
    log_text("ENERGY: TIMEOUT PASS\n");
    log_u64("ENERGY: TIMEOUT_LATENCY_NS ", timeout_elapsed_ns);

    /* 5. With no new sample, the last measurement becomes stale and invalid. */
    uint64_t now = now_ns();
    uint64_t since_success = now >= monitor.last_success_ns ? now - monitor.last_success_ns : 0U;
    if (since_success < LOG_STALE_TIMEOUT_NS) {
        sleep_ms((LOG_STALE_TIMEOUT_NS - since_success) / 1000000ULL + 20U);
    }
    now = now_ns();
    bh_energy_sample_t stale = {0};
    if (!bh_energy_monitor_is_stale(&monitor, now) ||
        !bh_energy_monitor_last_sample(&monitor, now, &stale) ||
        !stale.stale || stale.valid) {
        fail(&self, 8);
    }
    log_text("ENERGY: STALE DETECTION PASS\n");

    /* 6. The bus works again: a new valid sample is accepted. */
    const uint64_t sequence_before_recovery = monitor.sequence;
    const uint64_t recovery_started_ns = now_ns();
    const bh_modbus_status_t recovery_status = bh_energy_monitor_poll(&monitor, &sample);
    const uint64_t recovery_elapsed_ns = now_ns() - recovery_started_ns;
    if (recovery_status != BH_MODBUS_OK || !sample_matches(&sample) ||
        sample.sequence != sequence_before_recovery + 1U ||
        bh_energy_monitor_is_stale(&monitor, now_ns())) {
        fail(&self, 9);
    }
    log_text("ENERGY: RECOVERY PASS\n");
    log_u64("ENERGY: RECOVERY_LATENCY_NS ", recovery_elapsed_ns);

    /* 7. Wrong unit id with valid CRC is rejected. */
    const uint64_t sequence_before_wrong_unit = monitor.sequence;
    const uint64_t conn_before_wrong_unit = monitor.connection_errors;
    if (bh_energy_native_transport_set_fault(&transport, BH_ENERGY_FAULT_WRONG_UNIT) != 0) fail(&self, 12);
    const bh_modbus_status_t wrong_unit_status = bh_energy_monitor_poll(&monitor, &sample);
    if (bh_energy_native_transport_set_fault(&transport, BH_ENERGY_FAULT_NONE) != 0) fail(&self, 12);
    if (wrong_unit_status != BH_MODBUS_ERR_BAD_UNIT_ID || monitor.sequence != sequence_before_wrong_unit ||
        monitor.connection_errors <= conn_before_wrong_unit || sample.valid) {
        fail(&self, 12);
    }
    log_text("ENERGY: WRONG UNIT REJECTION PASS\n");

    /* 8. Malformed payload with valid CRC is rejected. */
    const uint64_t sequence_before_malformed = monitor.sequence;
    if (bh_energy_native_transport_set_fault(&transport, BH_ENERGY_FAULT_MALFORMED_PAYLOAD) != 0) fail(&self, 13);
    const bh_modbus_status_t malformed_status = bh_energy_monitor_poll(&monitor, &sample);
    if (bh_energy_native_transport_set_fault(&transport, BH_ENERGY_FAULT_NONE) != 0) fail(&self, 13);
    if (malformed_status != BH_MODBUS_ERR_BAD_LENGTH || monitor.sequence != sequence_before_malformed || sample.valid) {
        fail(&self, 13);
    }
    log_text("ENERGY: MALFORMED PAYLOAD REJECTION PASS\n");

    /* 9. Out-of-range measurement with valid CRC is rejected. */
    const uint64_t sequence_before_invalid = monitor.sequence;
    const uint64_t validation_before_invalid = monitor.validation_failures;
    if (bh_energy_native_transport_set_fault(&transport, BH_ENERGY_FAULT_INVALID_MEASUREMENT) != 0) fail(&self, 14);
    const bh_modbus_status_t invalid_status = bh_energy_monitor_poll(&monitor, &sample);
    if (bh_energy_native_transport_set_fault(&transport, BH_ENERGY_FAULT_NONE) != 0) fail(&self, 14);
    if (invalid_status != BH_MODBUS_OK || sample.valid || monitor.sequence != sequence_before_invalid ||
        monitor.validation_failures <= validation_before_invalid) {
        fail(&self, 14);
    }
    log_text("ENERGY: INVALID MEASUREMENT REJECTION PASS\n");

    /* 10. Repeated failures drive DEGRADED then OFFLINE. */
    bool degraded_seen = false;
    bool offline_seen = false;
    for (uint32_t i = 0; i < 6U; ++i) {
        if (bh_energy_native_transport_set_fault(&transport, BH_ENERGY_FAULT_DROP_REPLY) != 0) fail(&self, 15);
        const uint64_t t0 = now_ns();
        (void)t0;
        (void)bh_energy_monitor_poll(&monitor, &sample);
        if (bh_energy_native_transport_set_fault(&transport, BH_ENERGY_FAULT_NONE) != 0) fail(&self, 15);
        bh_energy_health_state_t st = bh_energy_monitor_health_state(&monitor);
        if (st == BH_ENERGY_HEALTH_DEGRADED) degraded_seen = true;
        if (st == BH_ENERGY_HEALTH_OFFLINE) offline_seen = true;
    }
    if (!degraded_seen || !offline_seen) fail(&self, 15);
    log_text("ENERGY: HEALTH DEGRADED PASS\n");
    log_text("ENERGY: HEALTH OFFLINE PASS\n");

    /* 11. Recovery after repeated failures. */
    const uint64_t seq_before_recovery2 = monitor.sequence;
    const bh_modbus_status_t rec_status = bh_energy_monitor_poll(&monitor, &sample);
    if (rec_status != BH_MODBUS_OK || !sample_matches(&sample) ||
        !bh_energy_monitor_should_poll(&monitor, now_ns())) {
        fail(&self, 16);
    }
    bh_energy_health_state_t after = bh_energy_monitor_health_state(&monitor);
    if (after != BH_ENERGY_HEALTH_RECOVERING && after != BH_ENERGY_HEALTH_HEALTHY) fail(&self, 16);
    /* one more successful poll to complete hysteresis */
    (void)bh_energy_monitor_poll(&monitor, &sample);
    if (bh_energy_monitor_health_state(&monitor) != BH_ENERGY_HEALTH_HEALTHY) fail(&self, 16);
    log_text("ENERGY: HEALTH RECOVERY PASS\n");

    /* 12. Bounded polling accounting. */
    bh_energy_monitor_note_missed_poll(&monitor, 3U);
    if (monitor.missed_poll_intervals < 3U) fail(&self, 17);
    log_text("ENERGY: BOUNDED POLLING PASS\n");

    /* Deterministic industrial alarm and anomaly scenarios. */
    bool high_seen = false;
    bool low_seen = false;
    if (bh_energy_native_transport_set_fault(&transport,
                                             BH_ENERGY_FAULT_HIGH_VOLTAGE) != 0) fail(&self, 18);
    (void)bh_energy_monitor_poll(&monitor, &sample);
    bh_ind_alarm_evaluate_all(&alarm_engine, &alarm_journal,
                              BH_ENERGY_ID_METER_SIMULATOR, 1U,
                              sample.voltage_dv, sample.quality,
                              now_ns(), &alarm_stats);
    sleep_ms(150U);
    if (bh_energy_native_transport_set_fault(&transport,
                                             BH_ENERGY_FAULT_HIGH_VOLTAGE) != 0) fail(&self, 18);
    (void)bh_energy_monitor_poll(&monitor, &sample);
    bh_ind_alarm_evaluate_all(&alarm_engine, &alarm_journal,
                              BH_ENERGY_ID_METER_SIMULATOR, 1U,
                              sample.voltage_dv, sample.quality,
                              now_ns(), &alarm_stats);
    if (alarm_engine.rules[0].state == BH_IND_STATE_ACTIVE &&
        alarm_engine.rules[0].last_reason == BH_IND_REASON_ACTIVATION_DEBOUNCE)
        high_seen = true;

    if (bh_energy_native_transport_set_fault(&transport,
                                             BH_ENERGY_FAULT_LOW_VOLTAGE) != 0) fail(&self, 18);
    (void)bh_energy_monitor_poll(&monitor, &sample);
    bh_ind_alarm_evaluate_all(&alarm_engine, &alarm_journal,
                              BH_ENERGY_ID_METER_SIMULATOR, 1U,
                              sample.voltage_dv, sample.quality,
                              now_ns(), &alarm_stats);
    if (alarm_engine.rules[0].state == BH_IND_STATE_ACTIVE)
        low_seen = true;

    if (!high_seen || !low_seen) fail(&self, 18);
    log_text("BH_IND_THRESHOLD_ALARM_PASS\n");

    if (bh_ind_alarm_acknowledge(&alarm_engine, &alarm_journal, 101U,
                                 now_ns()) != BH_IND_STATUS_OK &&
        alarm_engine.rules[0].state != BH_IND_STATE_ACKNOWLEDGED)
        fail(&self, 19);
    if (bh_energy_native_transport_set_fault(&transport,
                                             BH_ENERGY_FAULT_VOLTAGE_OSCILLATION) != 0) fail(&self, 19);
    (void)bh_energy_monitor_poll(&monitor, &sample);
    bh_ind_alarm_evaluate_all(&alarm_engine, &alarm_journal,
                              BH_ENERGY_ID_METER_SIMULATOR, 1U,
                              sample.voltage_dv, sample.quality,
                              now_ns(), &alarm_stats);
    sleep_ms(150U);
    (void)bh_energy_monitor_poll(&monitor, &sample);
    bh_ind_alarm_evaluate_all(&alarm_engine, &alarm_journal,
                              BH_ENERGY_ID_METER_SIMULATOR, 1U,
                              sample.voltage_dv, sample.quality,
                              now_ns(), &alarm_stats);
    if (alarm_engine.rules[0].state != BH_IND_STATE_CLEARED &&
        alarm_engine.rules[0].state != BH_IND_STATE_RECOVERY_PENDING)
        fail(&self, 19);
    log_text("BH_IND_HYSTERESIS_PASS\n");

    if (bh_energy_native_transport_set_fault(&transport,
                                             BH_ENERGY_FAULT_VOLTAGE_STUCK) != 0) fail(&self, 20);
    bool stuck_seen = false;
    for (uint32_t i = 0U; i < 4U; ++i) {
        (void)bh_energy_monitor_poll(&monitor, &sample);
        bh_ind_alarm_evaluate_all(&alarm_engine, &alarm_journal,
                                  BH_ENERGY_ID_METER_SIMULATOR, 1U,
                                  sample.voltage_dv, sample.quality,
                                  now_ns(), &alarm_stats);
    }
    stuck_seen = alarm_stats.stuck ||
                 alarm_engine.rules[0].state == BH_IND_STATE_ACTIVE;
    if (!stuck_seen) fail(&self, 20);
    log_text("BH_IND_ANOMALY_DETECTION_PASS\n");

    if (bh_energy_native_transport_set_fault(&transport,
                                             BH_ENERGY_FAULT_INVALID_MEASUREMENT) != 0) fail(&self, 21);
    (void)bh_energy_monitor_poll(&monitor, &sample);
    bh_ind_alarm_evaluate_all(&alarm_engine, &alarm_journal,
                              BH_ENERGY_ID_METER_SIMULATOR, 1U,
                              sample.voltage_dv, sample.quality,
                              now_ns(), &alarm_stats);
    if (alarm_engine.rules[0].state != BH_IND_STATE_DATA_INVALID ||
        sample.valid) fail(&self, 21);
    log_text("BH_IND_INVALID_DATA_REJECTED\n");

    if (bh_energy_native_transport_set_fault(&transport,
                                             BH_ENERGY_FAULT_NONE) != 0) fail(&self, 22);
    (void)bh_energy_monitor_poll(&monitor, &sample);
    bh_ind_alarm_evaluate_all(&alarm_engine, &alarm_journal,
                              BH_ENERGY_ID_METER_SIMULATOR, 1U,
                              sample.voltage_dv, sample.quality,
                              now_ns(), &alarm_stats);
    if (!sample.valid) fail(&self, 22);
    log_text("BH_IND_DEVICE_RECOVERY_PASS\n");

    if (bh_ind_alarm_journal_count(&alarm_journal) == 0U ||
        alarm_engine.journal_events == 0U) fail(&self, 23);
    log_text("BH_IND_EVENT_JOURNAL_PASS\n");
    log_text("BH_IND_DEMO_COMPLETE\n");

    /* 13. The fixed history keeps the newest samples and never grows. */
    bh_energy_log_t history;
    bh_energy_log_init(&history);
    for (uint32_t i = 0; i < LOG_HISTORY_ROUNDS; ++i) {
        if (bh_energy_monitor_poll(&monitor, &sample) != BH_MODBUS_OK || !sample_matches(&sample) ||
            !bh_energy_log_append(&history, &sample)) {
            fail(&self, 10);
        }
    }
    bh_energy_sample_t newest = {0};
    if (bh_energy_log_count(&history) != bh_energy_log_capacity(&history) ||
        history.appended != LOG_HISTORY_ROUNDS ||
        history.dropped != LOG_HISTORY_ROUNDS - bh_energy_log_capacity(&history) ||
        !bh_energy_log_get(&history, bh_energy_log_count(&history) - 1U, &newest) ||
        newest.sequence != monitor.sequence) {
        fail(&self, 10);
    }
    log_u64("ENERGY: LOG capacity=", bh_energy_log_capacity(&history));
    log_u64("ENERGY: LOG stored=", bh_energy_log_count(&history));
    log_u64("ENERGY: LOG dropped=", history.dropped);
    log_text("ENERGY: BOUNDED LOG PASS\n");

    /* 8. An idle logger sleeps instead of busy-waiting. */
    const uint64_t idle_start_ns = now_ns();
    sleep_ms(50U);
    if (now_ns() - idle_start_ns < 40000000ULL) fail(&self, 11);
    log_text("ENERGY: IDLE SLEEP PASS\n");

    bh_machine_report(&self, BH_BOOTSTRAP_EVENT_READY, 99);

    /* Keep polling through the same health-gated, no-catch-up step tested on host. */
    const uint64_t continuous_started_ns = now_ns();
    bh_energy_polling_t polling;
    if (!bh_energy_polling_init(&polling, config.poll_interval_ns, continuous_started_ns)) {
        fail(&self, 18);
    }
    log_u64("ENERGY: CONTINUOUS POLL_INTERVAL_NS=", config.poll_interval_ns);

    log_phase_t phase = LOG_PHASE_NORMAL;
    uint64_t continuous_valid = 0U;
    uint64_t continuous_invalid = 0U;
    uint64_t continuous_polls = 0U;
    uint64_t first_poll_ns = 0U;
    uint64_t last_poll_ns = 0U;
    uint64_t crc_injected_ns = 0U;
    uint64_t offline_detected_ns = 0U;
    uint64_t recovery_attempts = 0U;
    uint64_t last_recovery_attempt_ns = 0U;
    uint64_t minimum_recovery_gap_ns = UINT64_MAX;
    uint64_t missed_before_delay = 0U;
    uint64_t transitions_at_start = monitor.health.state_transitions;
    bool stale_reported = false;

    for (;;) {
        now = now_ns();
        bh_machine_alive(&self, now);
        bh_modbus_status_t poll_status = BH_MODBUS_OK;
        const bh_energy_health_state_t before_state = bh_energy_monitor_health_state(&monitor);
        const log_phase_t phase_before_poll = phase;
        const uint64_t attempts_before = monitor.poll_attempts;
        const bh_energy_poll_step_result_t step =
            bh_energy_polling_step(&polling, &monitor, now, &sample, &poll_status);
        if (step == BH_ENERGY_POLL_STEP_ERROR) fail(&self, 19);
        if (step == BH_ENERGY_POLL_STEP_WAIT ||
            step == BH_ENERGY_POLL_STEP_RECOVERY_WAIT) {
            sleep_until_ns(bh_energy_polling_next_deadline(&polling));
            continue;
        }
        if (step == BH_ENERGY_POLL_STEP_CLOCK_RESET) {
            log_u64("ENERGY: CLOCK REGRESSION count=", polling.clock_regressions);
            continue;
        }
        if (step != BH_ENERGY_POLL_STEP_COMPLETED || monitor.poll_attempts == attempts_before) {
            fail(&self, 20);
        }

        const uint64_t poll_ns = now_ns();
        if (continuous_polls == 0U) first_poll_ns = poll_ns;
        last_poll_ns = poll_ns;
        saturating_increment_u64(&continuous_polls);
        if (sample.valid && !sample.stale &&
            (sample.quality & BH_ENERGY_QUALITY_VALID) != 0U) {
            if (!bh_energy_log_append(&history, &sample)) fail(&self, 21);
            saturating_increment_u64(&continuous_valid);
        } else {
            saturating_increment_u64(&continuous_invalid);
        }

        const bh_energy_health_state_t after_state = bh_energy_monitor_health_state(&monitor);
        if (before_state == BH_ENERGY_HEALTH_OFFLINE &&
            (phase_before_poll == LOG_PHASE_DISCONNECTED ||
             phase_before_poll == LOG_PHASE_RECONNECTING)) {
            if (last_recovery_attempt_ns != 0U) {
                const uint64_t gap = now - last_recovery_attempt_ns;
                if (gap < config.recovery_interval_ns) fail(&self, 22);
                if (gap < minimum_recovery_gap_ns) minimum_recovery_gap_ns = gap;
            }
            last_recovery_attempt_ns = now;
            saturating_increment_u64(&recovery_attempts);
        }
        if (after_state != before_state) {
            log_text("ENERGY: HEALTH TRANSITION ");
            log_text(health_state_name(before_state));
            log_text(" -> ");
            log_text(health_state_name(after_state));
            log_text("\n");
            if (phase == LOG_PHASE_RECONNECTING &&
                before_state == BH_ENERGY_HEALTH_OFFLINE &&
                after_state == BH_ENERGY_HEALTH_RECOVERING &&
                sample.valid) {
                phase = LOG_PHASE_RECOVERING;
                log_text("ENERGY: CONTINUOUS RECONNECTION DETECTED\n");
                log_text("ENERGY: CONTINUOUS RECOVERING PASS\n");
            }
        }

        switch (phase) {
            case LOG_PHASE_NORMAL:
                if (continuous_valid >= 2U) {
                    if (bh_energy_native_transport_set_fault(
                            &transport, BH_ENERGY_FAULT_BAD_CRC) != 0) {
                        fail(&self, 23);
                    }
                    crc_injected_ns = now_ns();
                    phase = LOG_PHASE_CRC_FAILURE;
                    log_text("ENERGY: CONTINUOUS NORMAL PASS\n");
                    log_text("ENERGY: CONTINUOUS CRC INJECTED\n");
                }
                break;
            case LOG_PHASE_CRC_FAILURE:
                if (after_state == BH_ENERGY_HEALTH_OFFLINE) {
                    offline_detected_ns = poll_ns;
                    if (bh_energy_native_transport_set_fault(
                            &transport, BH_ENERGY_FAULT_DISCONNECTED) != 0) {
                        fail(&self, 24);
                    }
                    phase = LOG_PHASE_DISCONNECTED;
                    log_u64("ENERGY: CONTINUOUS CRC DETECTION_NS ",
                            offline_detected_ns >= crc_injected_ns
                                ? offline_detected_ns - crc_injected_ns
                                : 0U);
                    log_text("ENERGY: CONTINUOUS CRC OFFLINE PASS\n");
                    bh_energy_sample_t last_good = {0};
                    if (bh_energy_monitor_last_sample(&monitor, poll_ns, &last_good) &&
                        last_good.stale && !last_good.valid) {
                        log_u64("ENERGY: LAST GOOD STALE age_ns=",
                                poll_ns >= last_good.timestamp_ns
                                    ? poll_ns - last_good.timestamp_ns
                                    : 0U);
                        stale_reported = true;
                    }
                }
                break;
            case LOG_PHASE_DISCONNECTED:
                if (recovery_attempts >= 2U) {
                    if (bh_energy_native_transport_set_fault(
                            &transport, BH_ENERGY_FAULT_NONE) != 0) {
                        fail(&self, 25);
                    }
                    phase = LOG_PHASE_RECONNECTING;
                    log_u64("ENERGY: CONTINUOUS RECOVERY PROBES=", recovery_attempts);
                    log_u64("ENERGY: CONTINUOUS RECOVERY MIN_GAP_NS=",
                            minimum_recovery_gap_ns);
                    log_text("ENERGY: CONTINUOUS RECOVERY BOUNDED PASS\n");
                }
                break;
            case LOG_PHASE_RECONNECTING:
                break;
            case LOG_PHASE_RECOVERING:
                if (sample.valid && after_state == BH_ENERGY_HEALTH_HEALTHY) {
                    phase = LOG_PHASE_DELAYED;
                    log_u64("ENERGY: CONTINUOUS RECOVERY_DURATION_NS ",
                            poll_ns >= offline_detected_ns
                                ? poll_ns - offline_detected_ns
                                : 0U);
                    log_text("ENERGY: CONTINUOUS HEALTHY AGAIN PASS\n");
                    missed_before_delay = monitor.missed_poll_intervals;
                    const uint64_t delay_ns =
                        saturating_multiply_u64(config.poll_interval_ns, 3U);
                    sleep_until_ns(saturating_add_u64(poll_ns, delay_ns));
                }
                break;
            case LOG_PHASE_DELAYED:
                if (monitor.missed_poll_intervals <= missed_before_delay) fail(&self, 26);
                log_u64("ENERGY: CONTINUOUS MISSED_PERIODS=",
                        monitor.missed_poll_intervals - missed_before_delay);
                log_text("ENERGY: CONTINUOUS CATCHUP PREVENTED PASS\n");
                phase = LOG_PHASE_COLLECTING;
                break;
            case LOG_PHASE_COLLECTING:
                if (sample.valid && continuous_valid >= 4U) {
                    const uint64_t elapsed =
                        last_poll_ns >= first_poll_ns ? last_poll_ns - first_poll_ns : 0U;
                    log_u64("ENERGY: CONTINUOUS POLLS=", continuous_polls);
                    log_u64("ENERGY: CONTINUOUS VALID=", continuous_valid);
                    log_u64("ENERGY: CONTINUOUS INVALID=", continuous_invalid);
                    log_u64("ENERGY: CONTINUOUS MISSED=", monitor.missed_poll_intervals);
                    log_u64("ENERGY: CONTINUOUS TRANSITIONS=",
                            monitor.health.state_transitions - transitions_at_start);
                    log_u64("ENERGY: CONTINUOUS HISTORY_DROPPED=", history.dropped);
                    log_u64("ENERGY: CONTINUOUS OBSERVED_SPAN_NS=", elapsed);
                    log_u64("ENERGY: CONTINUOUS RECOVERY_ATTEMPTS=", recovery_attempts);
                    if (!stale_reported || continuous_valid < 4U ||
                        monitor.health.state != BH_ENERGY_HEALTH_HEALTHY) {
                        fail(&self, 27);
                    }
                    log_text("ENERGY: CONTINUOUS QUALIFICATION PASS\n");
                    phase = LOG_PHASE_QUALIFIED;
                }
                break;
            case LOG_PHASE_QUALIFIED:
                break;
        }

        (void)poll_status;
    }
}
