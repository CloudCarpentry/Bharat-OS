#pragma once
/*
 * BH-TIME-002A: deterministic virtual NTP server and network for host tests.
 * Not a real network runtime. No external sockets are used.
 */
#include <stdbool.h>
#include <stdint.h>

#include "services/time_sync/ntp_client.h"

#define BH_NTP_SIM_MAX_SERVERS 4u
#define BH_NTP_SIM_QUEUE 128u

typedef struct {
    uint32_t address;
    uint16_t port;
    bool available;
    uint32_t loss_percent;
    uint32_t duplicate_percent;
    uint64_t latency_ns;
    uint64_t latency_jitter_ns;
    uint64_t asymmetric_up_ns;
    uint64_t asymmetric_down_ns;
    uint64_t duplicate_delay_ns;
    int64_t clock_offset_ns;
    int64_t drift_ppb;
    int64_t clock_step_ns;
    uint64_t clock_step_at_ns;
    uint64_t rate_limit_ns;
    uint32_t rate_limit_code; /* 0 = RATE, or a KoD reference id */
    uint8_t stratum;
} bh_ntp_sim_server_config_t;

typedef struct {
    uint64_t due_ns;
    uint64_t order;
    uint32_t address;
    uint16_t port;
    uint16_t len;
    uint8_t data[BH_NTP_PACKET_SIZE];
} bh_ntp_sim_packet_t;

typedef struct {
    bh_ntp_sim_server_config_t cfg;
    uint64_t last_request_ns;
    bool has_last_request;
    uint64_t requests;
    uint64_t replies;
    uint64_t rate_limited;
    uint64_t dropped_unavailable;
    uint64_t dropped_loss;
} bh_ntp_sim_server_t;

typedef struct {
    uint32_t server_count;
    bh_ntp_sim_server_t servers[BH_NTP_SIM_MAX_SERVERS];
    uint64_t base_ntp_raw;
    bh_ntp_sim_packet_t queue[BH_NTP_SIM_QUEUE];
    uint32_t queue_len;
    uint32_t rng_state;
    uint64_t next_order;
    uint64_t sent_by_client;
    uint64_t delivered;
} bh_ntp_simnet_t;

void bh_ntp_simnet_init(bh_ntp_simnet_t *sim, uint32_t seed,
                        int64_t base_unix_seconds, uint32_t base_unix_nanoseconds);

/* Add a server configuration and return its index, or -1 if full. */
int bh_ntp_simnet_add_server(bh_ntp_simnet_t *sim,
                             const bh_ntp_sim_server_config_t *cfg);

bh_ntp_transport_t bh_ntp_simnet_transport(bh_ntp_simnet_t *sim);
