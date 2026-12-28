#ifndef BHARAT_STACKS_MODBUS_METER_SERVER_POSIX_H
#define BHARAT_STACKS_MODBUS_METER_SERVER_POSIX_H

/* Host-only loopback Modbus TCP server for the simulated read-only meter.
 * Reuses the freestanding library's stream assembler, server PDU handler and
 * TCP codec. It is not part of bharatos_stack_modbus. */

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "modbus_tcp_posix.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    BH_MODBUS_METER_FAULT_NONE = 0,
    BH_MODBUS_METER_FAULT_DISCONNECT,      /* close before replying */
    BH_MODBUS_METER_FAULT_TRUNCATE,        /* send partial frame then close */
    BH_MODBUS_METER_FAULT_PARTIAL_TIMEOUT, /* send partial, delay, then close */
    BH_MODBUS_METER_FAULT_BAD_TX_ID,       /* reply with transaction_id + 1 */
    BH_MODBUS_METER_FAULT_BAD_PROTO_ID,    /* reply with protocol_id = 1 */
    BH_MODBUS_METER_FAULT_DELAY,           /* delay response past deadline */
    BH_MODBUS_METER_FAULT_EXTRA_RESPONSE   /* reply plus an extra ADU */
} bh_modbus_meter_fault_t;

typedef struct {
    uint16_t port;                 /* 0 selects an ephemeral loopback port */
    bh_modbus_meter_fault_t fault; /* applied once to first request */
    uint64_t fault_delay_ns;       /* delay for DELAY/PARTIAL_TIMEOUT */
    size_t truncate_bytes;         /* 0: half for TRUNCATE, 5 for PARTIAL */
    bool close_after_each_response;
    size_t response_chunk_size;    /* 0: whole frame; >0: fragment response */
    uint64_t response_chunk_delay_ns;
    uint64_t max_requests;         /* 0: unlimited */
} bh_modbus_meter_server_config_t;

typedef struct {
    uint64_t accepted_connections;
    uint64_t requests;
    uint64_t responses_sent;
    uint64_t exceptions_sent;
    uint64_t bytes_sent;
    uint64_t fault_events;
} bh_modbus_meter_server_stats_t;

typedef struct {
    bh_modbus_posix_listener_t listener;
    bh_modbus_meter_sim_t *sim;
    bh_modbus_meter_server_config_t config;
    bh_modbus_meter_server_stats_t stats;
    bool fault_applied;
} bh_modbus_meter_server_t;

bh_modbus_status_t bh_modbus_meter_server_init(bh_modbus_meter_server_t *server,
                                               const bh_modbus_meter_server_config_t *config,
                                               bh_modbus_meter_sim_t *sim,
                                               uint16_t *out_port);

/* Blocking serve loop. Stops when *stop becomes true or max_requests is hit. */
void bh_modbus_meter_server_run(bh_modbus_meter_server_t *server,
                                const atomic_bool *stop);

const bh_modbus_meter_server_stats_t *bh_modbus_meter_server_stats(
    const bh_modbus_meter_server_t *server);

void bh_modbus_meter_server_close(bh_modbus_meter_server_t *server);

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_STACKS_MODBUS_METER_SERVER_POSIX_H */
