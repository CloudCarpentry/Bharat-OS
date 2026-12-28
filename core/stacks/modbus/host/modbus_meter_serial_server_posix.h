#ifndef BHARAT_STACKS_MODBUS_METER_SERIAL_SERVER_POSIX_H
#define BHARAT_STACKS_MODBUS_METER_SERIAL_SERVER_POSIX_H

/* Host-only PTY Modbus RTU serial server for the simulated read-only meter.
 * Owns a pseudo-terminal master; the client opens the reported slave path as
 * a serial device. Reuses the freestanding library's RTU stream assembler,
 * server PDU handler, RTU encoder/decoder and meter register map. It is not
 * part of bharatos_stack_modbus.
 *
 * PTY testing does not validate RS-485 electrical behaviour or hardware
 * half-duplex direction control. */

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "modbus_serial_posix.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    BH_MODBUS_SERIAL_FAULT_NONE = 0,
    BH_MODBUS_SERIAL_FAULT_DROP,     /* receive request, send no reply */
    BH_MODBUS_SERIAL_FAULT_BAD_CRC,  /* reply with corrupted CRC */
    BH_MODBUS_SERIAL_FAULT_TRUNCATE, /* send partial frame, no CRC */
    BH_MODBUS_SERIAL_FAULT_BAD_UNIT, /* reply with a different unit id */
    BH_MODBUS_SERIAL_FAULT_DELAY,    /* delay response past deadline */
    BH_MODBUS_SERIAL_FAULT_CHUNKED   /* split response into chunked writes */
} bh_modbus_serial_fault_t;

typedef struct {
    bh_modbus_rtu_config_t rtu;        /* baud 0 -> 9600 8N1 */
    uint8_t unit_id;                   /* server unit id; 0 -> 1 */
    bh_modbus_serial_fault_t fault;    /* applied once at fault_at_request */
    uint32_t fault_at_request;         /* 1-based request index; 0 -> 1 */
    uint64_t fault_delay_ns;           /* DELAY / chunk delay */
    size_t truncate_bytes;             /* 0 -> half frame */
    size_t chunk_size;                 /* CHUNKED chunk size; 0 -> 4 */
    uint64_t max_requests;             /* 0: unlimited */
} bh_modbus_serial_server_config_t;

typedef struct {
    uint64_t requests;
    uint64_t responses_sent;
    uint64_t exceptions_sent;
    uint64_t bytes_sent;
    uint64_t bytes_received;
    uint64_t fault_events;
    uint64_t rejected_frames;
    uint64_t ignored_requests;
} bh_modbus_serial_server_stats_t;

typedef struct {
    int master_fd;
    char slave_path[BH_MODBUS_SERIAL_PATH_MAX];
    bh_modbus_meter_sim_t *sim;
    bh_modbus_serial_server_config_t config;
    bh_modbus_serial_server_stats_t stats;
    bh_modbus_rtu_stream_t stream;
    uint32_t request_index;
    bool fault_applied;
} bh_modbus_serial_meter_server_t;

bh_modbus_status_t bh_modbus_serial_meter_server_init(
    bh_modbus_serial_meter_server_t *server,
    const bh_modbus_serial_server_config_t *config,
    bh_modbus_meter_sim_t *sim);

const char *bh_modbus_serial_meter_server_slave_path(
    const bh_modbus_serial_meter_server_t *server);

/* Blocking serve loop. Stops when *stop becomes true or max_requests is hit. */
void bh_modbus_serial_meter_server_run(bh_modbus_serial_meter_server_t *server,
                                       const atomic_bool *stop);

const bh_modbus_serial_server_stats_t *bh_modbus_serial_meter_server_stats(
    const bh_modbus_serial_meter_server_t *server);

void bh_modbus_serial_meter_server_close(bh_modbus_serial_meter_server_t *server);

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_STACKS_MODBUS_METER_SERIAL_SERVER_POSIX_H */
