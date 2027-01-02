#pragma once
/*
 * BH-TIME-003A bounded PTP end-to-end delay and clock-offset estimator.
 * It emits candidates and quality reports only; it never adjusts a clock.
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "services/time_sync/ptp_packet.h"
#include "services/time_sync/ptp_timestamp.h"
#include "services/time_sync/time_sync.h"

#define BH_PTP_MAX_SYNC_PENDING 16u
#define BH_PTP_MAX_DELAY_PENDING 16u
#define BH_PTP_MAX_SAMPLES 16u

typedef enum {
    BH_PTP_STATE_UNSYNCED = 0,
    BH_PTP_STATE_LOCAL,
    BH_PTP_STATE_ACCEPTED,
    BH_PTP_STATE_HOLDOVER,
    BH_PTP_STATE_EXPIRED
} bh_ptp_state_t;

typedef struct {
    uint8_t domain;
    uint64_t source_stale_ns;
    uint64_t max_holdover_ns;
    uint64_t max_path_delay_ns;
    uint64_t max_abs_offset_ns;
    uint64_t max_uncertainty_ns;
    int64_t holdover_drift_ppb;
} bh_ptp_engine_config_t;

typedef struct {
    bool used;
    bool sync_seen;
    bool follow_seen;
    uint16_t sequence_id;
    bh_ptp_port_identity_t source;
    bh_ptp_timestamp_t sync_timestamp;
    bh_ptp_timestamp_t follow_timestamp;
    int64_t sync_correction_ns;
    int64_t follow_correction_ns;
    uint64_t sync_local_ns;
    uint64_t received_ns;
} bh_ptp_sync_pending_t;

typedef struct {
    bool used;
    uint16_t sequence_id;
    bh_ptp_port_identity_t source;
    uint64_t transmit_local_ns;
    int64_t correction_ns;
} bh_ptp_delay_pending_t;

typedef struct {
    int64_t offset_ns;
    int64_t path_delay_ns;
    uint64_t uncertainty_ns;
    uint64_t monotonic_ns;
    uint16_t sync_sequence;
    uint16_t delay_sequence;
} bh_ptp_sample_t;

typedef struct {
    bh_ptp_engine_config_t cfg;
    bh_ptp_sync_pending_t sync_pending[BH_PTP_MAX_SYNC_PENDING];
    bh_ptp_delay_pending_t delay_pending[BH_PTP_MAX_DELAY_PENDING];
    bh_ptp_sample_t history[BH_PTP_MAX_SAMPLES];
    uint32_t history_count;
    uint32_t history_head;
    uint64_t last_accept_ns;
    bool ever_accepted;
    int64_t filtered_offset_ns;
    int64_t estimated_drift_ppb;
    uint64_t filtered_uncertainty_ns;
    uint32_t accepted_samples;
    uint32_t rejected_malformed;
    uint32_t rejected_duplicate;
    uint32_t rejected_stale;
    uint32_t rejected_implausible;
    uint32_t rejected_unsupported;
    uint32_t rejected_out_of_order;
} bh_ptp_engine_t;

typedef struct {
    bh_ptp_state_t state;
    time_quality_t legacy_quality;
    bool have_offset;
    bool holding_over;
    bool reference_lost;
    uint64_t monotonic_ns;
    uint64_t last_sample_age_ns;
    int64_t offset_ns;
    int64_t estimated_drift_ppb;
    uint64_t uncertainty_ns;
    uint64_t path_delay_ns;
} bh_ptp_report_t;

bh_ptp_engine_config_t bh_ptp_engine_default_config(void);
bool bh_ptp_engine_init(bh_ptp_engine_t *engine,
                        const bh_ptp_engine_config_t *cfg);
void bh_ptp_engine_feed(bh_ptp_engine_t *engine, uint64_t capture_monotonic_ns,
                        const uint8_t *buf, size_t len);
void bh_ptp_engine_report(const bh_ptp_engine_t *engine, uint64_t now_ns,
                          bh_ptp_report_t *out);
bool bh_ptp_engine_get_candidate(const bh_ptp_engine_t *engine,
                                  uint64_t now_ns,
                                  bh_ptp_sample_t *out);
