#include "../can_service.h"
#include <lib/base/string.h>
#include <stddef.h>
#include <bharat/cap/cap_validate.h>
#include <bharat/uapi/capability/rights.h>
#include <bharat/uapi/syscall/bh_syscall.h>
#if !defined(BHARAT_CAN_NO_MAIN) || defined(BHARAT_CAN_TEST_RUNTIME)
#include <bharat/service/service_runtime.h>
#include <bharat/runtime/runtime.h>
#include <bharat/uapi/init/bootstrap.h>
#endif

static can_service_backend_ops_t g_backend;
static bool g_loopback[CAN_CTRL_MAX_CONTROLLERS];
static uint64_t g_invalid_rx_drops[CAN_CTRL_MAX_CONTROLLERS];
static uint64_t g_invalid_tx_drops[CAN_CTRL_MAX_CONTROLLERS];
#define CAN_SVC_MAX_UNRELEASED_CAPS (CAN_SVC_MAX_CLIENTS * 2U)
static uint32_t g_unreleased_caps[CAN_SVC_MAX_UNRELEASED_CAPS];
static uint32_t g_unreleased_caps_count;

#if !defined(BHARAT_CAN_NO_MAIN) || defined(BHARAT_CAN_TEST_RUNTIME)
static int64_t can_close_capability(uint32_t cap) {
    bharat_sys_cap_invoke_args_t args = {
        .cap_id = cap,
        .opcode = BH_CAP_OP_CLOSE,
    };
    return bharat_syscall(BH_SYS_CAPABILITY_INVOKE,
                          (long)(uintptr_t)&args, 0, 0, 0, 0, 0);
}

static bool can_cap_close_completed(int64_t status) {
    return status == BH_OK ||
           status == BH_ERR_NOT_FOUND ||
           status == BH_ERR_STALE_CAPABILITY;
}

static bool can_cap_close_retryable(int64_t status) {
    return status == BH_ERR_TIMEOUT || status == BH_ERR_TRY_AGAIN;
}

static bool can_track_unreleased_cap(uint32_t cap) {
    for (uint32_t i = 0U; i < g_unreleased_caps_count; ++i) {
        if (g_unreleased_caps[i] == cap) {
            return true;
        }
    }
    if (g_unreleased_caps_count >= CAN_SVC_MAX_UNRELEASED_CAPS) {
        return false;
    }
    g_unreleased_caps[g_unreleased_caps_count++] = cap;
    return true;
}

static bool can_close_received_cap(uint32_t cap) {
    int64_t status = can_close_capability(cap);
    if (can_cap_close_completed(status)) {
        return true;
    }
    bool tracked = can_track_unreleased_cap(cap);
    return tracked && can_cap_close_retryable(status);
}

static bool can_retry_unreleased_caps(void) {
    uint32_t pending = 0U;
    bool retryable = true;
    for (uint32_t i = 0U; i < g_unreleased_caps_count; ++i) {
        uint32_t cap = g_unreleased_caps[i];
        int64_t status = can_close_capability(cap);
        if (!can_cap_close_completed(status)) {
            g_unreleased_caps[pending++] = cap;
            if (!can_cap_close_retryable(status)) {
                retryable = false;
            }
        }
    }
    g_unreleased_caps_count = pending;
    return retryable;
}
#endif

static void can_count_invalid_tx(uint8_t controller_id) {
    if (controller_id < CAN_CTRL_MAX_CONTROLLERS &&
        g_invalid_tx_drops[controller_id] != UINT64_MAX) {
        g_invalid_tx_drops[controller_id]++;
    }
}

void can_service_init(void) {
    can_subs_reset();
    can_gateway_reset();
    can_diag_reset();
    memset(g_loopback, 0, sizeof(g_loopback));
    memset(&g_backend, 0, sizeof(g_backend));
    memset(g_invalid_rx_drops, 0, sizeof(g_invalid_rx_drops));
    memset(g_invalid_tx_drops, 0, sizeof(g_invalid_tx_drops));
    memset(g_unreleased_caps, 0, sizeof(g_unreleased_caps));
    g_unreleased_caps_count = 0U;
}

void can_service_set_tx_handler(can_hw_tx_fn_t tx_fn, void *ctx) {
    memset(&g_backend, 0, sizeof(g_backend));
    g_backend.transmit = tx_fn;
    g_backend.context = ctx;
}

int can_service_bind_backend(const can_service_backend_ops_t *ops) {
    if (!ops || !ops->transmit || !ops->receive || !ops->get_state ||
        !ops->get_stats || !ops->set_loopback || !ops->context) {
        return -1;
    }
    g_backend = *ops;
    return 0;
}

int can_service_poll_backend(void) {
    if (!g_backend.receive) {
        return -1;
    }
    int received = 0;
    for (uint32_t i = 0U; i < CAN_SVC_RX_POLL_BUDGET; ++i) {
        can_frame_t frame;
        memset(&frame, 0, sizeof(frame));
        int result = g_backend.receive(&frame, g_backend.context);
        if (result == 0) {
            return received;
        }
        if (result != 1) {
            return -1;
        }
        if (!can_service_validate_frame(&frame)) {
            if (frame.controller_id < CAN_CTRL_MAX_CONTROLLERS &&
                g_invalid_rx_drops[frame.controller_id] != UINT64_MAX) {
                g_invalid_rx_drops[frame.controller_id]++;
            }
            continue;
        }
        (void)can_subs_dispatch_rx(&frame, NULL, NULL);
        received++;
    }
    return received;
}

int can_service_receive(const can_ipc_caller_t *caller,
                        uint32_t client_id,
                        can_frame_t *out_frame) {
    if (!caller || caller->caller_id == 0U || !out_frame ||
        (caller->rights & CAN_RIGHT_SUBSCRIBE) == 0U) {
        return -1;
    }
    uint32_t owned_client_id = 0U;
    uint32_t registered_rights = 0U;
    if (!can_subs_lookup_by_owner(caller->caller_id, &owned_client_id,
                                  &registered_rights) ||
        owned_client_id != client_id ||
        (registered_rights & CAN_RIGHT_SUBSCRIBE) == 0U) {
        return -1;
    }
    return can_subs_receive(caller->caller_id, client_id, out_frame);
}

int can_service_release_client(const can_ipc_caller_t *caller,
                               uint32_t client_id) {
    if (!caller || caller->caller_id == 0U) {
        return -1;
    }
    uint32_t owned_client_id = 0U;
    if (!can_subs_lookup_by_owner(caller->caller_id, &owned_client_id, NULL) ||
        owned_client_id != client_id) {
        return -1;
    }
    return can_subs_release_client(caller->caller_id, client_id);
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

#if !defined(BHARAT_CAN_NO_MAIN) || defined(BHARAT_CAN_TEST_RUNTIME)
static uint32_t can_rights_from_kernel_rights(uint64_t rights) {
    uint32_t can_rights = 0U;
    if ((rights & BH_CAP_RIGHT_READ) != 0U) {
        can_rights |= CAN_RIGHT_SUBSCRIBE | CAN_RIGHT_DIAG;
    }
    if ((rights & BH_CAP_RIGHT_WRITE) != 0U) {
        can_rights |= CAN_RIGHT_TX;
    }
    if ((rights & BH_CAP_RIGHT_EXECUTE) != 0U) {
        can_rights |= CAN_RIGHT_LOOPBACK | CAN_RIGHT_GATEWAY;
    }
    return can_rights;
}

static bool can_validate_reply_capability(const bh_service_ctx_t *ctx,
                                          const bh_ipc_receive_envelope_v1_t *envelope) {
    if (!ctx || ctx->service_id != CAN_SVC_ENDPOINT_ID || !envelope ||
        envelope->version != BH_IPC_RECEIVE_ENVELOPE_VERSION_V1 ||
        envelope->struct_size != sizeof(*envelope) ||
        (envelope->valid_fields & BH_IPC_ENVELOPE_F_REPLY_SEND_CAP) == 0U ||
        envelope->reply_send_cap == 0U ||
        envelope->reply_send_cap == BHARAT_CAP_INVALID_HANDLE) {
        return false;
    }

    bharat_cap_validation_result_t result;
    memset(&result, 0, sizeof(result));
    bharat_cap_status_t status = bharat_cap_validate(
        envelope->reply_send_cap,
        BHARAT_CAP_OBJ_ENDPOINT,
        0U,
        BH_CAP_RIGHT_ENDPOINT_SEND,
        NULL,
        &result);
    return status == BHARAT_CAP_OK && result.allowed &&
           result.status == BHARAT_CAP_OK &&
           result.descriptor.handle == envelope->reply_send_cap &&
           result.descriptor.object_type == BHARAT_CAP_OBJ_ENDPOINT &&
           (result.descriptor.rights & BH_CAP_RIGHT_ENDPOINT_SEND) != 0U &&
           (result.descriptor.owner_principal_id == 0U ||
            result.descriptor.owner_principal_id ==
                envelope->sender_process_object_id);
}

static bool validate_kernel_authority_right(
    const bh_ipc_receive_envelope_v1_t *envelope,
    uint64_t required_right) {
    bharat_cap_scope_t scope = {
        .kind = BHARAT_CAP_SCOPE_SERVICE,
        .scope_id = CAN_SVC_ENDPOINT_ID,
    };
    bharat_cap_validation_result_t result;
    memset(&result, 0, sizeof(result));
    bharat_cap_status_t status = bharat_cap_validate(
        envelope->authority_cap,
        BHARAT_CAP_OBJ_DEVICE,
        0U,
        required_right,
        &scope,
        &result);
    return status == BHARAT_CAP_OK && result.allowed &&
           result.status == BHARAT_CAP_OK &&
           result.descriptor.handle == envelope->authority_cap &&
           result.descriptor.object_type == BHARAT_CAP_OBJ_DEVICE &&
           (result.descriptor.rights & required_right) == required_right &&
           result.descriptor.scope.kind == BHARAT_CAP_SCOPE_SERVICE &&
           result.descriptor.scope.scope_id == CAN_SVC_ENDPOINT_ID &&
           (result.descriptor.owner_principal_id == 0U ||
            result.descriptor.owner_principal_id == envelope->sender_process_object_id);
}

static bool can_authorize_envelope(const bh_service_ctx_t *ctx,
                                   const bh_ipc_receive_envelope_v1_t *envelope,
                                   const can_ipc_request_t *request,
                                   can_ipc_caller_t *caller) {
    const uint64_t required_fields =
        BH_IPC_ENVELOPE_F_SENDER_PID |
        BH_IPC_ENVELOPE_F_SENDER_PROCESS_OBJECT |
        BH_IPC_ENVELOPE_F_BOOT_SESSION |
        BH_IPC_ENVELOPE_F_SERVICE_INCARNATION |
        BH_IPC_ENVELOPE_F_AUTHORITY_CAP |
        BH_IPC_ENVELOPE_F_REPLY_SEND_CAP;
    const uint64_t supported_rights =
        BH_CAP_RIGHT_READ | BH_CAP_RIGHT_WRITE | BH_CAP_RIGHT_EXECUTE;
    uint64_t required_rights = 0U;

    if (!ctx || ctx->service_id != CAN_SVC_ENDPOINT_ID ||
        !envelope || !request || !caller ||
        envelope->version != BH_IPC_RECEIVE_ENVELOPE_VERSION_V1 ||
        envelope->struct_size != sizeof(*envelope) ||
        (envelope->valid_fields & required_fields) != required_fields ||
        envelope->reserved0 != 0U ||
        envelope->sender_pid == 0U ||
        envelope->sender_process_object_id == 0U ||
        ctx->boot_session_id == 0U ||
        envelope->boot_session_id != ctx->boot_session_id ||
        ctx->incarnation_id == 0U ||
        envelope->service_incarnation_id != ctx->incarnation_id ||
        envelope->authority_cap == 0U ||
        envelope->authority_cap == BHARAT_CAP_INVALID_HANDLE ||
        envelope->reply_send_cap == 0U ||
        envelope->reply_send_cap == BHARAT_CAP_INVALID_HANDLE ||
        envelope->authority_cap == envelope->reply_send_cap ||
        envelope->authority_object_type != BH_IPC_AUTHORITY_TYPE_DEVICE ||
        envelope->authority_rights == 0U ||
        (envelope->authority_rights & ~supported_rights) != 0U) {
        return false;
    }

    switch (request->op) {
        case CAN_IPC_OP_REGISTER_CLIENT:
            break;
        case CAN_IPC_OP_SUBSCRIBE_FILTER:
        case CAN_IPC_OP_UNSUBSCRIBE_FILTER:
        case CAN_IPC_OP_QUERY_STATS:
        case CAN_IPC_OP_QUERY_STATE:
            required_rights = BH_CAP_RIGHT_READ;
            break;
        case CAN_IPC_OP_TRANSMIT_FRAME:
            required_rights = BH_CAP_RIGHT_WRITE;
            break;
        case CAN_IPC_OP_SET_LOOPBACK:
        case CAN_IPC_OP_INSTALL_GATEWAY_RULE:
            required_rights = BH_CAP_RIGHT_EXECUTE;
            break;
        default:
            return false;
    }

    if ((required_rights & envelope->authority_rights) != required_rights) {
        return false;
    }

    for (uint64_t right = BH_CAP_RIGHT_READ;
         right <= BH_CAP_RIGHT_EXECUTE;
         right <<= 1U) {
        if ((envelope->authority_rights & right) != 0U &&
            !validate_kernel_authority_right(envelope, right)) {
            return false;
        }
    }

    caller->caller_id = envelope->sender_process_object_id;
    caller->rights = can_rights_from_kernel_rights(envelope->authority_rights);
    return caller->rights != 0U;
}
#endif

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
            if (!authorize_client(caller, req, CAN_RIGHT_TX, &cid)) {
                resp->status = -1;
                return -1;
            }
            if (!can_service_validate_frame(&req->transmit.frame)) {
                can_count_invalid_tx(req->transmit.frame.controller_id);
                if (!g_backend.get_stats) {
                    (void)can_diag_record_drop(
                        req->transmit.frame.controller_id);
                }
                resp->status = -1;
                return -1;
            }
            if ((unsigned)req->transmit.priority >
                    (unsigned)CAN_TX_PRIORITY_CRITICAL ||
                !g_backend.transmit) {
                can_count_invalid_tx(req->transmit.frame.controller_id);
                if (!g_backend.get_stats) {
                    (void)can_diag_record_drop(
                        req->transmit.frame.controller_id);
                }
                resp->status = -1;
                return -1;
            }
            resp->status = g_backend.transmit(&req->transmit.frame,
                                              req->transmit.priority,
                                              g_backend.context);
            if (resp->status == 0 && !g_backend.get_stats) {
                (void)can_diag_record_tx(req->transmit.frame.controller_id);
            } else if (resp->status != 0 && !g_backend.get_stats) {
                (void)can_diag_record_drop(req->transmit.frame.controller_id);
            }
            return resp->status;
        case CAN_IPC_OP_QUERY_STATS:
            if (!authorize_client(caller, req, CAN_RIGHT_DIAG, &cid)) {
                resp->status = -1;
                return -1;
            }
            if (req->query.controller_id >= CAN_CTRL_MAX_CONTROLLERS) {
                resp->status = -1;
                return -1;
            }
            if (g_backend.get_stats) {
                resp->status = g_backend.get_stats(req->query.controller_id,
                                                   &resp->stats.stats,
                                                   g_backend.context);
                if (resp->status == 0) {
                    uint8_t controller_id = req->query.controller_id;
                    uint64_t drops =
                        can_subs_total_receive_drops(controller_id);
                    if (UINT64_MAX - drops <
                        g_invalid_rx_drops[controller_id]) {
                        drops = UINT64_MAX;
                    } else {
                        drops += g_invalid_rx_drops[controller_id];
                    }
                    if (UINT64_MAX - resp->stats.stats.rx_drops < drops) {
                        resp->stats.stats.rx_drops = UINT64_MAX;
                    } else {
                        resp->stats.stats.rx_drops += drops;
                    }
                    if (UINT64_MAX - resp->stats.stats.tx_drops <
                        g_invalid_tx_drops[controller_id]) {
                        resp->stats.stats.tx_drops = UINT64_MAX;
                    } else {
                        resp->stats.stats.tx_drops +=
                            g_invalid_tx_drops[controller_id];
                    }
                }
            } else {
                resp->status = can_diag_get_stats(req->query.controller_id,
                                                  &resp->stats.stats);
            }
            return resp->status;
        case CAN_IPC_OP_QUERY_STATE:
            if (!authorize_client(caller, req, CAN_RIGHT_DIAG, &cid)) {
                resp->status = -1;
                return -1;
            }
            if (req->query.controller_id >= CAN_CTRL_MAX_CONTROLLERS) {
                resp->status = -1;
                return -1;
            }
            resp->status = g_backend.get_state
                ? g_backend.get_state(req->query.controller_id,
                                      &resp->state.state, g_backend.context)
                : can_diag_get_state(req->query.controller_id,
                                     &resp->state.state);
            return resp->status;
        case CAN_IPC_OP_SET_LOOPBACK:
            if (!authorize_client(caller, req, CAN_RIGHT_LOOPBACK, &cid) ||
                req->loopback.controller_id >= CAN_CTRL_MAX_CONTROLLERS ||
                !g_backend.set_loopback) {
                resp->status = -1;
                return -1;
            }
            resp->status = g_backend.set_loopback(req->loopback.controller_id,
                                                  req->loopback.enable,
                                                  g_backend.context);
            if (resp->status != 0) {
                return resp->status;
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

#if !defined(BHARAT_CAN_NO_MAIN) || defined(BHARAT_CAN_TEST_RUNTIME)
bharat_status_t bh_service_handle_msg(bh_service_ctx_t *ctx, const bh_msg_t *msg) {
    if (!ctx || !msg) {
        return BHARAT_STATUS_ERR_INVALID_ARG;
    }
    bool unreleased_cap_error = !can_retry_unreleased_caps();
    can_ipc_response_t resp;
    can_ipc_request_t request;
    can_ipc_caller_t caller = {0};
    memset(&resp, 0, sizeof(resp));

    bool reply_cap_present =
        (msg->envelope.valid_fields & BH_IPC_ENVELOPE_F_REPLY_SEND_CAP) != 0U &&
        msg->envelope.reply_send_cap != 0U &&
        msg->envelope.reply_send_cap != BHARAT_CAP_INVALID_HANDLE;
    bool reply_cap_authorized =
        reply_cap_present &&
        can_validate_reply_capability(ctx, &msg->envelope);
    bool request_valid =
        msg->header.header_version == BHARAT_IPC_HEADER_VERSION_V1 &&
        msg->header.service_id == CAN_SVC_ENDPOINT_ID &&
        msg->payload && msg->payload_size == sizeof(request) &&
        msg->header.payload_size == sizeof(request) &&
        (((msg->envelope.valid_fields & BH_IPC_ENVELOPE_F_MESSAGE_ID) == 0U) ||
         (msg->envelope.message_id != 0U &&
          msg->header.message_id == msg->envelope.message_id));

    if (request_valid) {
        memcpy(&request, msg->payload, sizeof(request));
        request_valid = request.op == msg->header.opcode;
    }

    if (unreleased_cap_error) {
        resp.status = -1;
    } else if (!reply_cap_authorized) {
        resp.status = -1;
    } else if (!request_valid) {
        resp.status = -1;
    } else if (!can_authorize_envelope(ctx, &msg->envelope, &request, &caller)) {
        resp.status = -1;
    } else {
        (void)can_service_handle_request(&caller, &request, &resp);
    }

    bharat_status_t result = unreleased_cap_error
        ? BHARAT_STATUS_ERR_INTERNAL
        : BHARAT_STATUS_OK;
    if (reply_cap_authorized) {
        bharat_ipc_msg_header_t reply_hdr = {
            .header_version = BHARAT_IPC_HEADER_VERSION_V1,
            .service_id = CAN_SVC_ENDPOINT_ID,
            .opcode = msg->header.opcode,
            .payload_size = sizeof(resp),
            .message_id =
                (msg->envelope.valid_fields & BH_IPC_ENVELOPE_F_MESSAGE_ID) != 0U
                    ? msg->envelope.message_id
                    : msg->header.message_id
        };
        if (bharat_ipc_send_ex(
                (bharat_ipc_endpoint_t)msg->envelope.reply_send_cap,
                &reply_hdr, &resp, 0U) != BHARAT_IPC_STATUS_OK) {
            result = BHARAT_STATUS_ERR_INTERNAL;
        }
    }

    bool release_ok = true;
    if ((msg->envelope.valid_fields & BH_IPC_ENVELOPE_F_REPLY_SEND_CAP) != 0U &&
        msg->envelope.reply_send_cap != 0U &&
        msg->envelope.reply_send_cap != BHARAT_CAP_INVALID_HANDLE &&
        !can_close_received_cap(msg->envelope.reply_send_cap)) {
        release_ok = false;
    }
    if ((msg->envelope.valid_fields & BH_IPC_ENVELOPE_F_AUTHORITY_CAP) != 0U &&
        msg->envelope.authority_cap != 0U &&
        msg->envelope.authority_cap != BHARAT_CAP_INVALID_HANDLE &&
        msg->envelope.authority_cap != msg->envelope.reply_send_cap &&
        !can_close_received_cap(msg->envelope.authority_cap)) {
        release_ok = false;
    }
    if (!release_ok) {
        result = BHARAT_STATUS_ERR_INTERNAL;
    }

    return result;
}

static int can_service_run_loop(void) {
    const bharat_user_startup_t *startup = bharat_runtime_get_startup();
    if (!startup || startup->abi_version != 1U ||
        startup->struct_size < sizeof(*startup) ||
        startup->bootstrap.abi_version != 1U ||
        startup->bootstrap.struct_size < sizeof(startup->bootstrap) ||
        startup->bootstrap.boot_session_id == 0U ||
        startup->bootstrap.service_receive_endpoint == 0U ||
        startup->bootstrap.service_receive_endpoint == BHARAT_CAP_INVALID_HANDLE) {
        (void)bharat_bootstrap_report(BH_BOOTSTRAP_EVENT_FAILED,
                                      BHARAT_STATUS_ERR_INTERNAL);
        return -1;
    }

    bharat_runtime_log("CANMGR_BLOCKED: trusted process and service incarnation identities are absent\n");
    (void)bharat_bootstrap_report(BH_BOOTSTRAP_EVENT_FAILED,
                                  BHARAT_STATUS_ERR_UNSUPPORTED);
    return -1;
}

void can_service_loop(void) {
    (void)can_service_run_loop();
}
#else
void can_service_loop(void) {
    /* Host unit tests that build with BHARAT_CAN_NO_MAIN do not start IPC. */
}
#endif

#ifndef BHARAT_CAN_NO_MAIN
int main(void) {
    can_service_init();
    return can_service_run_loop() == 0 ? 0 : 1;
}
#endif
