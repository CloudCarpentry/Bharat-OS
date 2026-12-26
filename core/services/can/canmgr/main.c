#include "../can_service.h"
#include <stddef.h>
#include <string.h>

static can_hw_tx_fn_t g_tx_fn = NULL;
static void *g_tx_ctx = NULL;
static bool g_loopback[CAN_CTRL_MAX_CONTROLLERS];

void can_service_init(void) {
    can_subs_reset();
    can_gateway_reset();
    can_diag_reset();
    memset(g_loopback, 0, sizeof(g_loopback));
    g_tx_fn = NULL;
    g_tx_ctx = NULL;
}

void can_service_set_tx_handler(can_hw_tx_fn_t tx_fn, void *ctx) {
    g_tx_fn = tx_fn;
    g_tx_ctx = ctx;
}

int can_service_handle_request(const can_ipc_request_t *req, can_ipc_response_t *resp) {
    if (!req || !resp) {
        return -1;
    }
    memset(resp, 0, sizeof(*resp));

    switch (req->op) {
        case CAN_IPC_OP_REGISTER_CLIENT: {
            uint32_t cid = 0u;
            resp->status = can_subs_register_client(&cid);
            if (resp->status == 0) {
                resp->register_res.client_id = cid;
            }
            return resp->status;
        }
        case CAN_IPC_OP_SUBSCRIBE_FILTER:
            resp->status = can_subs_subscribe(req->client_id, &req->subscribe.filter);
            return resp->status;
        case CAN_IPC_OP_UNSUBSCRIBE_FILTER:
            resp->status = can_subs_unsubscribe(req->client_id, &req->unsubscribe.filter);
            return resp->status;
        case CAN_IPC_OP_TRANSMIT_FRAME:
            if (!can_subs_client_valid(req->client_id) ||
                !can_service_validate_frame(&req->transmit.frame)) {
                resp->status = -1;
                return -1;
            }
            if (!g_tx_fn) {
                (void)can_diag_record_drop(req->transmit.frame.controller_id);
                resp->status = -1;
                return -1;
            }
            resp->status = g_tx_fn(&req->transmit.frame, req->transmit.priority, g_tx_ctx);
            if (resp->status == 0) {
                (void)can_diag_record_tx(req->transmit.frame.controller_id);
            } else {
                (void)can_diag_record_drop(req->transmit.frame.controller_id);
            }
            return resp->status;
        case CAN_IPC_OP_QUERY_STATS:
            resp->status = can_diag_get_stats(req->query.controller_id, &resp->stats.stats);
            return resp->status;
        case CAN_IPC_OP_QUERY_STATE:
            resp->status = can_diag_get_state(req->query.controller_id, &resp->state.state);
            return resp->status;
        case CAN_IPC_OP_SET_LOOPBACK:
            if (!can_subs_client_valid(req->client_id) ||
                req->loopback.controller_id >= CAN_CTRL_MAX_CONTROLLERS) {
                resp->status = -1;
                return -1;
            }
            g_loopback[req->loopback.controller_id] = req->loopback.enable;
            resp->status = 0;
            return 0;
        case CAN_IPC_OP_INSTALL_GATEWAY_RULE:
            if (!can_subs_client_valid(req->client_id)) {
                resp->status = -1;
                return -1;
            }
            resp->status = can_gateway_install_rule(req->gateway.src_controller_id,
                                                    req->gateway.dst_controller_id,
                                                    &req->gateway.filter);
            return resp->status;
        default:
            resp->status = -1;
            return -1;
    }
}

void can_service_loop(void) {
    /* IPC receive loop wiring pending real service_runtime endpoint */
}

#ifndef BHARAT_CAN_NO_MAIN
int main(void) {
    can_service_init();
    can_service_loop();
    return 0;
}
#endif
