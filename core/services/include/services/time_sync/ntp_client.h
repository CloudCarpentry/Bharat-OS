#pragma once
/*
 * BH-TIME-002A: bounded NTPv4 client, multi-source filter, clock quality
 * and holdover foundation.
 *
 * This is an isolated protocol/estimation module. It never changes the
 * kernel monotonic clock, scheduler deadlines, CPU budgets or timers.
 * NTP packets parsed here are unauthenticated and are not cryptographic trust.
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "services/time_sync/ntp_packet.h"
#include "services/time_sync/ntp_timestamp.h"
#include "services/time_sync/time_sync.h"

#define BH_NTP_MAX_SOURCES 8u
#define BH_NTP_SAMPLE_HISTORY 8u

typedef enum {
    BH_NTP_STATE_UNSYNCED = 0,
    BH_NTP_STATE_LOCAL,
    BH_NTP_STATE_ACCEPTED,
    BH_NTP_STATE_HOLDOVER,
    BH_NTP_STATE_DEGRADED,
    BH_NTP_STATE_EXPIRED
} bh_ntp_state_t;

typedef struct {
    uint32_t address;
    uint16_t port;
    int32_t preference;       /* higher value is preferred */
    uint8_t poll_exponent;    /* initial poll interval, 2^poll seconds [4..17] */
    uint8_t max_poll_exponent;
} bh_ntp_source_config_t;

typedef struct {
    uint32_t source_count;
    bh_ntp_source_config_t sources[BH_NTP_MAX_SOURCES];

    /* Seed for the local civil clock at init_monotonic_ns. */
    int64_t local_unix_seconds;
    uint32_t local_unix_nanoseconds;

    uint64_t response_timeout_ns;
    uint64_t retry_interval_ns;
    uint32_t max_retries;

    uint64_t source_stale_ns;          /* freshness limit for a source */
    uint64_t max_holdover_ns;          /* bounded holdover duration */
    uint64_t max_roundtrip_delay_ns;
    uint64_t max_abs_offset_ns;        /* plausibility bound for a sample */
    uint64_t max_offset_step_ns;       /* per-source outlier/jump limit */
    uint64_t max_source_disagreement_ns;
    uint64_t max_uncertainty_ns;       /* degraded/expired uncertainty limit */

    int64_t holdover_drift_ppb;        /* bounded positive drift slope */
    uint64_t holdover_aging_ppb_per_s; /* linear aging term, ppb per second */

    uint64_t rate_limit_backoff_ns;
    uint64_t deny_backoff_ns;
    uint64_t failed_source_cooldown_ns;

    /* Ignore server poll field changes beyond this range. */
    uint8_t min_accepted_poll;
    uint8_t max_accepted_poll;
} bh_ntp_client_config_t;

typedef struct {
    void *ctx;
    int (*send)(void *ctx, uint64_t now_ns, uint32_t address, uint16_t port,
                const uint8_t *data, size_t len);
    int (*recv)(void *ctx, uint64_t now_ns, uint32_t *address, uint16_t *port,
                uint8_t *buf, size_t cap, size_t *len_out);
} bh_ntp_transport_t;

typedef struct {
    int64_t offset_ns;
    int64_t delay_ns;
    uint64_t dispersion_ns;
    uint64_t receive_monotonic_ns;
    uint64_t server_transmit_ntp;
    uint8_t poll;
    uint8_t stratum;
} bh_ntp_sample_t;

typedef struct {
    bh_ntp_source_config_t cfg;
    uint8_t poll_exponent;
    bool request_outstanding;
    bool ever_accepted;
    bool failed;
    uint64_t next_poll_ns;
    uint64_t request_deadline_ns;
    uint64_t request_sent_ns;
    uint64_t request_tx_ntp;
    uint32_t retry_count;
    uint64_t disabled_until_ns;
    uint64_t failed_until_ns;
    uint64_t last_accept_ns;
    uint64_t last_response_xmit_ts;
    bool has_last_response;
    int64_t last_offset_ns;
    bool has_last_offset;
    int64_t filtered_offset_ns;
    uint64_t filtered_delay_ns;
    uint64_t filtered_dispersion_ns;
    int64_t estimated_drift_ppb;
    uint64_t history_count;
    uint32_t history_head;
    bh_ntp_sample_t history[BH_NTP_SAMPLE_HISTORY];
    uint32_t accepted_samples;
    uint32_t outlier_rejections;
    uint32_t timeout_count;
    uint32_t kod_rate_count;
    uint32_t kod_deny_count;
} bh_ntp_source_t;

typedef struct {
    bh_ntp_client_config_t cfg;
    bh_ntp_transport_t transport;
    uint64_t init_monotonic_ns;
    bh_ntp_source_t sources[BH_NTP_MAX_SOURCES];
    uint32_t source_count;
    uint64_t last_accept_ns;
    bool ever_accepted;
    uint32_t last_accept_source;
    int64_t last_offset_ns;
    int64_t last_drift_ppb;
    uint64_t last_uncertainty_ns;
    uint64_t last_dispersion_ns;
    uint64_t last_delay_ns;
    uint32_t active_source;
    uint32_t requests_sent;
    uint32_t accepted_responses;
    uint32_t rejected_malformed;
    uint32_t rejected_unsolicited;
    uint32_t rejected_duplicate;
    uint32_t rejected_stale;
    uint32_t rejected_implausible;
    uint32_t rejected_outlier;
    uint32_t timeouts;
    uint32_t kod_rate_total;
    uint32_t kod_deny_total;
    uint64_t last_tx_ntp;
} bh_ntp_client_t;

typedef struct {
    bh_ntp_state_t state;
    time_quality_t legacy_quality; /* mapped to existing enum, not redefined */
    bool unauthenticated;
    bool have_offset;
    bool holding_over;
    bool disagreement;
    uint32_t active_source;
    uint32_t fresh_sources;
    uint64_t monotonic_ns;
    uint64_t last_sample_age_ns;
    int64_t offset_ns;
    int64_t estimated_drift_ppb;
    uint64_t uncertainty_ns;
    uint64_t dispersion_ns;
    uint64_t roundtrip_delay_ns;
    uint64_t disagreement_ns;
} bh_ntp_report_t;

typedef struct {
    bool valid;
    bool unauthenticated;
    bh_ntp_state_t state;
    time_quality_t legacy_quality;
    uint32_t source_index;
    uint64_t monotonic_ns;
    int64_t offset_ns;
    int64_t drift_ppb;
    uint64_t uncertainty_ns;
    bh_ntp_civil_t estimated_civil_time;
} bh_ntp_candidate_t;

bh_ntp_client_config_t bh_ntp_client_default_config(void);

/* Initialize a client. Returns false on invalid configuration. */
bool bh_ntp_client_init(bh_ntp_client_t *client,
                        const bh_ntp_client_config_t *cfg,
                        const bh_ntp_transport_t *transport,
                        uint64_t init_monotonic_ns);

/*
 * Advance the client at an injected monotonic time. Receives pending
 * responses, sends due requests, handles timeout/backoff and updates state.
 * The injected clock is read-only and is never modified.
 */
void bh_ntp_client_poll(bh_ntp_client_t *client, uint64_t now_ns);

/* Current quality and holdover report. */
void bh_ntp_client_report(const bh_ntp_client_t *client, uint64_t now_ns,
                          bh_ntp_report_t *out);

/* Candidate clock-correlation sample output. */
bool bh_ntp_client_get_candidate(const bh_ntp_client_t *client, uint64_t now_ns,
                                 bh_ntp_candidate_t *out);
