#ifndef BHARAT_SERVICES_CAN_H
#define BHARAT_SERVICES_CAN_H

#include <stdint.h>
#include <stdbool.h>
#include "services/can/can_service_protocol.h"

/* These constants would normally be in a shared IDL or common header */
#define CAN_SVC_ENDPOINT_ID  400
#define CAN_SVC_MAX_CLIENTS  16
#define CAN_SVC_MAX_FILTERS  64
#define CAN_GW_MAX_RULES     32
#define CAN_SVC_RX_QUEUE_DEPTH 4U
#define CAN_SVC_RX_POLL_BUDGET 16U

/* IPC Message Types */
typedef enum {
    CAN_IPC_MSG_REGISTER_CLIENT = 1,
    CAN_IPC_MSG_SUBSCRIBE,
    CAN_IPC_MSG_UNSUBSCRIBE,
    CAN_IPC_MSG_SEND_FRAME,
    CAN_IPC_MSG_RECV_FRAME,
    CAN_IPC_MSG_GET_STATS
} can_ipc_msg_type_t;

/* Separate capability rights enforced per operation (simulation only). */
#define CAN_RIGHT_SUBSCRIBE  (1u << 0)
#define CAN_RIGHT_TX         (1u << 1)
#define CAN_RIGHT_GATEWAY    (1u << 2)
#define CAN_RIGHT_LOOPBACK   (1u << 3)
#define CAN_RIGHT_DIAG       (1u << 4)

/* Caller identity and granted rights MUST come from the kernel-delivered
 * message envelope, never from fields inside can_ipc_request_t. */
typedef struct {
    uint64_t caller_id;
    uint32_t rights;
} can_ipc_caller_t;

typedef void (*can_client_deliver_fn_t)(uint32_t client_id, const can_frame_t *frame, void *ctx);
typedef int (*can_hw_tx_fn_t)(const can_frame_t *frame, can_tx_priority_t priority, void *ctx);
typedef int (*can_hw_rx_fn_t)(can_frame_t *out_frame, void *ctx);
typedef int (*can_hw_state_fn_t)(uint8_t controller_id,
                                 can_controller_state_t *out_state,
                                 void *ctx);
typedef int (*can_hw_stats_fn_t)(uint8_t controller_id,
                                 can_controller_stats_t *out_stats,
                                 void *ctx);
typedef int (*can_hw_loopback_fn_t)(uint8_t controller_id, bool enabled, void *ctx);

/* Backend callbacks are service-owned adapters, not kernel controller pointers.
 * receive returns 1 for a frame, 0 when empty and a negative value on error. */
typedef struct {
    can_hw_tx_fn_t transmit;
    can_hw_rx_fn_t receive;
    can_hw_state_fn_t get_state;
    can_hw_stats_fn_t get_stats;
    can_hw_loopback_fn_t set_loopback;
    void *context;
} can_service_backend_ops_t;

void can_service_init(void);
void can_service_loop(void);
void can_service_set_tx_handler(can_hw_tx_fn_t tx_fn, void *ctx);
int can_service_bind_backend(const can_service_backend_ops_t *ops);
int can_service_poll_backend(void);
int can_service_receive(const can_ipc_caller_t *caller,
                        uint32_t client_id,
                        can_frame_t *out_frame);
int can_service_release_client(const can_ipc_caller_t *caller,
                               uint32_t client_id);
int can_service_handle_request(const can_ipc_caller_t *caller,
                               const can_ipc_request_t *req,
                               can_ipc_response_t *resp);

/* Frame validation */
bool can_service_validate_frame(const can_frame_t *frame);

/* Client & filter subscription manager */
void can_subs_reset(void);
int can_subs_register_client(uint32_t *out_client_id);
int can_subs_register_client_for(uint64_t owner_id, uint32_t rights, uint32_t *out_client_id);
bool can_subs_lookup_by_owner(uint64_t owner_id, uint32_t *out_client_id, uint32_t *out_rights);
bool can_subs_client_valid(uint32_t client_id);
int can_subs_subscribe(uint32_t client_id, const can_filter_t *filter);
int can_subs_unsubscribe(uint32_t client_id, const can_filter_t *filter);
int can_subs_release_client(uint64_t owner_id, uint32_t client_id);
int can_subs_receive(uint64_t owner_id, uint32_t client_id, can_frame_t *out_frame);
uint32_t can_subs_receive_depth(uint64_t owner_id, uint32_t client_id);
uint64_t can_subs_receive_drops(uint64_t owner_id, uint32_t client_id);
uint64_t can_subs_total_receive_drops(uint8_t controller_id);
int can_subs_dispatch_rx(const can_frame_t *frame, can_client_deliver_fn_t deliver_fn, void *ctx);

/* Gateway forwarding rules */
void can_gateway_reset(void);
int can_gateway_install_rule(uint8_t src_ctrl, uint8_t dst_ctrl, const can_filter_t *filter);
int can_gateway_forward(const can_frame_t *frame, can_hw_tx_fn_t tx_fn, void *ctx);

/* Diagnostics & controller state/stats */
void can_diag_reset(void);
int can_diag_set_state(uint8_t controller_id, can_controller_state_t state);
int can_diag_get_state(uint8_t controller_id, can_controller_state_t *out_state);
int can_diag_record_tx(uint8_t controller_id);
int can_diag_record_rx(uint8_t controller_id);
int can_diag_record_drop(uint8_t controller_id);
int can_diag_get_stats(uint8_t controller_id, can_controller_stats_t *out_stats);

#endif // BHARAT_SERVICES_CAN_H
