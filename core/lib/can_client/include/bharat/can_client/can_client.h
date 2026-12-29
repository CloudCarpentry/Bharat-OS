#ifndef BHARAT_CAN_CLIENT_H
#define BHARAT_CAN_CLIENT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "bharat/uapi/syscall/bh_syscall_status.h"
#include "stack/can/can_filter.h"
#include "stack/can/can_frame.h"

#ifdef __cplusplus
extern "C" {
#endif

#ifndef BH_CAN_CLIENT_MAX_FILTERS
#define BH_CAN_CLIENT_MAX_FILTERS 16U
#endif

#define BH_CAN_MAX_CONTROLLERS 8U

#define BH_CAN_RPC_OP_REGISTER_CLIENT    1U
#define BH_CAN_RPC_OP_SUBSCRIBE_FILTER   2U
#define BH_CAN_RPC_OP_UNSUBSCRIBE_FILTER 3U
#define BH_CAN_RPC_OP_TRANSMIT_FRAME     4U
#define BH_CAN_RPC_OP_QUERY_STATS        5U
#define BH_CAN_RPC_OP_QUERY_STATE        6U

typedef enum {
    BH_CAN_TX_PRIORITY_BEST_EFFORT = 0,
    BH_CAN_TX_PRIORITY_REALTIME = 1,
    BH_CAN_TX_PRIORITY_CRITICAL = 2
} bh_can_tx_priority_t;

typedef enum {
    BH_CAN_CTRL_STOPPED = 0,
    BH_CAN_CTRL_ERROR_ACTIVE = 1,
    BH_CAN_CTRL_ERROR_PASSIVE = 2,
    BH_CAN_CTRL_BUS_OFF = 3,
    BH_CAN_CTRL_RECOVERING = 4
} bh_can_ctrl_state_t;

typedef struct {
    uint64_t tx_frames;
    uint64_t rx_frames;
    uint64_t tx_errors;
    uint64_t rx_errors;
    uint64_t bus_off_count;
    uint64_t rx_drops_overflow;
} bh_can_ctrl_stats_t;

typedef struct {
    uint32_t op;
    uint32_t client_id;
    union {
        struct {
            can_filter_t filter;
        } subscribe;
        struct {
            can_filter_t filter;
        } unsubscribe;
        struct {
            can_frame_t frame;
            bh_can_tx_priority_t priority;
        } transmit;
        struct {
            uint8_t controller_id;
        } query;
    };
} bh_can_rpc_req_t;

typedef struct {
    int32_t status;
    union {
        struct {
            uint32_t client_id;
        } register_res;
        struct {
            bh_can_ctrl_stats_t stats;
        } stats;
        struct {
            bh_can_ctrl_state_t state;
        } state;
    };
} bh_can_rpc_resp_t;

/* Transport-independent backend vtable (native IPC adapter or test/sim bus). */
typedef struct bh_can_transport_ops {
    bh_status_t (*call)(void *ctx,
                        const bh_can_rpc_req_t *req,
                        bh_can_rpc_resp_t *resp,
                        uint32_t timeout_ms);
} bh_can_transport_ops_t;

typedef struct bh_can_rx_slot {
    can_frame_t frame;
    uint64_t rx_timestamp_us;
} bh_can_rx_slot_t;

typedef struct bh_can_client_stats {
    uint64_t tx_frames;
    uint64_t tx_failures;
    uint64_t rx_frames;
    uint64_t rx_drops_overflow;
    uint64_t timeouts;
    uint64_t service_restarts;
    uint64_t controller_bus_offs;
} bh_can_client_stats_t;

typedef struct bh_can_client {
    bool connected;
    bool registered;
    uint32_t client_id;
    uint32_t service_generation;
    uint8_t controller_id;
    uint32_t default_timeout_ms;

    const bh_can_transport_ops_t *transport;
    void *transport_ctx;

    /* Caller-owned bounded receive ring buffer (no heap allocation). */
    bh_can_rx_slot_t *rx_ring;
    uint32_t rx_capacity;
    uint32_t rx_head;
    uint32_t rx_tail;
    uint32_t rx_count;

    /* Active subscriptions for deterministic re-subscription after service restart. */
    can_filter_t filters[BH_CAN_CLIENT_MAX_FILTERS];
    bool filter_active[BH_CAN_CLIENT_MAX_FILTERS];
    uint32_t filter_count;

    bh_can_client_stats_t stats;
} bh_can_client_t;

bh_status_t bh_can_client_init(bh_can_client_t *client,
                               const bh_can_transport_ops_t *transport,
                               void *transport_ctx,
                               bh_can_rx_slot_t *rx_ring,
                               uint32_t rx_capacity,
                               uint32_t default_timeout_ms);

bh_status_t bh_can_client_connect(bh_can_client_t *client);
bh_status_t bh_can_client_register(bh_can_client_t *client);
bh_status_t bh_can_client_release(bh_can_client_t *client);

bh_status_t bh_can_client_select_controller(bh_can_client_t *client, uint8_t controller_id);

bh_status_t bh_can_client_subscribe(bh_can_client_t *client, const can_filter_t *filter);
bh_status_t bh_can_client_unsubscribe(bh_can_client_t *client, const can_filter_t *filter);

bh_status_t bh_can_client_send(bh_can_client_t *client,
                               const can_frame_t *frame,
                               bh_can_tx_priority_t priority,
                               uint32_t timeout_ms);

bh_status_t bh_can_client_deliver_rx(bh_can_client_t *client,
                                     const can_frame_t *frame,
                                     uint64_t timestamp_us);

bh_status_t bh_can_client_recv(bh_can_client_t *client,
                               can_frame_t *out_frame,
                               uint64_t *out_timestamp_us);

bh_status_t bh_can_client_query_state(bh_can_client_t *client,
                                      bh_can_ctrl_state_t *out_state);

bh_status_t bh_can_client_query_stats(bh_can_client_t *client,
                                      bh_can_ctrl_stats_t *out_stats);

bh_status_t bh_can_client_handle_service_restart(bh_can_client_t *client,
                                                 uint32_t new_generation);

void bh_can_client_get_client_stats(const bh_can_client_t *client,
                                    bh_can_client_stats_t *out_stats);

const bh_can_transport_ops_t *bh_can_native_ipc_transport(void);
bh_status_t bh_can_native_ipc_init(void *ipc_ctx, uint32_t service_endpoint_cap);

#ifdef __cplusplus
}
#endif

#endif /* BHARAT_CAN_CLIENT_H */
