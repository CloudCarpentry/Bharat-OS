#pragma once
/*
 * Deterministic PTP virtual network for host tests.
 * No actual sockets, NIC timestamps or clock adjustment.
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "services/time_sync/ptp_engine.h"

#define BH_PTP_SIM_QUEUE 128u

typedef struct {
    bool used;
    uint64_t due_ns;
    uint64_t capture_ns;
    uint16_t len;
    uint8_t bytes[BH_PTP_DELAY_RESP_SIZE];
} bh_ptp_sim_packet_t;

typedef struct {
    uint32_t seed;
    uint64_t now_ns;
    uint64_t interval_ns;
    uint64_t base_ns;
    int64_t reference_drift_ppb;
    int64_t client_drift_ppb;
    int64_t clock_jump_ns;
    uint64_t symmetric_delay_ns;
    uint64_t forward_extra_ns;
    uint64_t reverse_extra_ns;
    uint32_t loss_percent;
    bool duplicate_packets;
    bool follow_before_sync;
    bool reference_failed;
    uint16_t sequence_id;
    bh_ptp_port_identity_t reference_port;
    bh_ptp_port_identity_t client_port;
    bh_ptp_sim_packet_t queue[BH_PTP_SIM_QUEUE];
} bh_ptp_simnet_t;

void bh_ptp_simnet_init(bh_ptp_simnet_t *sim, uint32_t seed,
                        uint64_t start_ns, uint64_t interval_ns);
void bh_ptp_simnet_reset_reference(bh_ptp_simnet_t *sim);
void bh_ptp_simnet_fail_reference(bh_ptp_simnet_t *sim);
void bh_ptp_simnet_jump_client(bh_ptp_simnet_t *sim, int64_t jump_ns);
void bh_ptp_simnet_tick(bh_ptp_simnet_t *sim, bh_ptp_engine_t *engine,
                        uint64_t now_ns);
