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

static bool authorize_client(const can_ipc_caller_t *caller,
                             const can_ipc_request_t *req,
                             uint32_t required_right,
                             uint32_t *out_client_id) {
    uint32_t bound_cid = 0u;
    uint32_t bound_rights = 0u;
    if (!can_subs_lookup_by_owner(caller->caller_id, &bound_cid, &bound_rights)) {
        return false;
    }
    /* Reject attempts to act as another client via request payload. */
    if (req->client_id != 0u && req->client_id != bound_cid) {
        return false;
    }
    uint32_t effective_rights = caller->rights & bound_rights;
    if ((effective_rights & required_right) != required_right) {
        return false;
    }
    if (out_client_id) {
        *out_client_id = bound_cid;
    }
    return true;
}

int can_service_handle_request(const can_ipc_caller_t *caller,
                               const can_ipc_request_t *req,
                               can_ipc_response_t *resp) {
    if (!req || !resp) {
        return -1;
    }
    memset(resp, 0, sizeof(*resp));

    /* Fail closed when kernel-delivered caller identity is absent. */
    if (!caller || caller->caller_id == 0u) {
        resp->status = -1;
        return -1;
    }

    uint32_t cid = 0u;

    switch (req->op) {
        case CAN_IPC_OP_REGISTER_CLIENT:
            resp->status = can_subs_register_client_for(caller->caller_id, caller->rights, &cid);
            if (resp->status == 0) {
                resp->register_res.client_id = cid;
            }
            return resp->status;
        case CAN_IPC_OP_SUBSCRIBE_FILTER:
            if (!authorize_client(caller, req, CAN_RIGHT_SUBSCRIBE, &cid)) {
                resp->status = -1;
                return -1;
            }
            resp->status = can_subs_subscribe(cid, &req->subscribe.filter);
            return resp->status;
        case CAN_IPC_OP_UNSUBSCRIBE_FILTER:
            if (!authorize_client(caller, req, CAN_RIGHT_SUBSCRIBE, &cid)) {
                resp->status = -1;
                return -1;
            }
            resp->status = can_subs_unsubscribe(cid, &req->unsubscribe.filter);
            return resp->status;
        case CAN_IPC_OP_TRANSMIT_FRAME:
            if (!authorize_client(caller, req, CAN_RIGHT_TX, &cid) ||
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
            if ((caller->rights & CAN_RIGHT_DIAG) == 0u) {
                resp->status = -1;
                return -1;
            }
            resp->status = can_diag_get_stats(req->query.controller_id, &resp->stats.stats);
            return resp->status;
        case CAN_IPC_OP_QUERY_STATE:
            if ((caller->rights & CAN_RIGHT_DIAG) == 0u) {
                resp->status = -1;
                return -1;
            }
            resp->status = can_diag_get_state(req->query.controller_id, &resp->state.state);
            return resp->status;
        case CAN_IPC_OP_SET_LOOPBACK:
            if (!authorize_client(caller, req, CAN_RIGHT_LOOPBACK, &cid) ||
                req->loopback.controller_id >= CAN_CTRL_MAX_CONTROLLERS) {
                resp->status = -1;
                return -1;
            }
            g_loopback[req->loopback.controller_id] = req->loopback.enable;
            resp->status = 0;
            return 0;
        case CAN_IPC_OP_INSTALL_GATEWAY_RULE:
            if (!authorize_client(caller, req, CAN_RIGHT_GATEWAY, &cid)) {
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
