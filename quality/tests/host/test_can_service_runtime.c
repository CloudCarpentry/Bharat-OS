#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "can_service.h"
#include <bharat/service/service_runtime.h>
#include <bharat/cap/cap_validate.h>
#include <bharat/runtime/runtime.h>
#include <bharat/uapi/capability/rights.h>
#include <bharat/uapi/init/bootstrap.h>
#include <bharat/uapi/syscall/bh_syscall.h>

/* Test stubs for service_runtime / IPC transport (simulation only). */
static int g_send_calls = 0;
static bharat_ipc_endpoint_t g_last_reply_ep = BHARAT_CAP_INVALID_HANDLE;
static bharat_ipc_msg_header_t g_last_reply_hdr;
static can_ipc_response_t g_last_reply_resp;
static bharat_ipc_endpoint_t g_closed_caps[64];
static uint32_t g_closed_cap_count = 0U;
static int32_t g_close_status = BHARAT_IPC_STATUS_OK;
static bharat_cap_status_t g_cap_status = BHARAT_CAP_OK;
static bharat_cap_status_t g_reply_status = BHARAT_CAP_OK;
static uint64_t g_cap_owner_id = 0U;
static uint64_t g_reply_owner_id = 0U;
static bharat_user_startup_t g_startup;
static uint32_t g_bootstrap_events[4];
static uint32_t g_bootstrap_event_count = 0U;
static int g_runtime_log_calls = 0;

int32_t bharat_ipc_send(bharat_ipc_endpoint_t endpoint,
                        const bharat_ipc_msg_header_t *header,
                        const void *payload) {
    g_send_calls++;
    g_last_reply_ep = endpoint;
    if (header) {
        g_last_reply_hdr = *header;
    }
    if (payload && header && header->payload_size == sizeof(g_last_reply_resp)) {
        memcpy(&g_last_reply_resp, payload, sizeof(g_last_reply_resp));
    }
    return 0;
}

int32_t bharat_ipc_send_ex(bharat_ipc_endpoint_t endpoint,
                           const bharat_ipc_msg_header_t *header,
                           const void *payload,
                           uint64_t timeout_ticks) {
    (void)timeout_ticks;
    return bharat_ipc_send(endpoint, header, payload);
}

int64_t bharat_syscall(long sysno,
                       long arg1,
                       long arg2,
                       long arg3,
                       long arg4,
                       long arg5,
                       long arg6) {
    (void)arg2;
    (void)arg3;
    (void)arg4;
    (void)arg5;
    (void)arg6;
    assert(sysno == BH_SYS_CAPABILITY_INVOKE);
    const bharat_sys_cap_invoke_args_t *args =
        (const bharat_sys_cap_invoke_args_t *)(uintptr_t)arg1;
    assert(args && args->opcode == BH_CAP_OP_CLOSE);
    if (g_closed_cap_count < (uint32_t)(sizeof(g_closed_caps) / sizeof(g_closed_caps[0]))) {
        g_closed_caps[g_closed_cap_count++] = (bharat_ipc_endpoint_t)args->cap_id;
    }
    switch (g_close_status) {
        case BHARAT_IPC_STATUS_OK:
            return BH_OK;
        case BHARAT_IPC_STATUS_ERR_BUSY:
            return BH_ERR_TRY_AGAIN;
        case BHARAT_IPC_STATUS_ERR_TIMEOUT:
            return BH_ERR_TIMEOUT;
        case BHARAT_IPC_STATUS_ERR_PERM:
            return BH_ERR_ACCESS_DENIED;
        default:
            return BH_ERR_INTERNAL;
    }
}

bharat_ipc_endpoint_t service_runtime_create_endpoint(bharat_service_id_t service_id,
                                                      uint32_t flags) {
    (void)service_id;
    (void)flags;
    return BHARAT_CAP_INVALID_HANDLE;
}

static bharat_cap_status_t validate_capability(
    bharat_cap_handle_t handle,
    bharat_cap_object_type_t object_type,
    uint64_t object_id,
    uint64_t required_rights,
    const bharat_cap_scope_t *scope,
    bharat_cap_validation_result_t *result) {
    (void)object_id;
    if (!result) {
        return BHARAT_CAP_INVALID;
    }
    memset(result, 0, sizeof(*result));
    bharat_cap_status_t status =
        object_type == BHARAT_CAP_OBJ_ENDPOINT ? g_reply_status : g_cap_status;
    result->status = status;
    if (status != BHARAT_CAP_OK) {
        return status;
    }

    result->allowed = true;
    result->descriptor.handle = handle;
    result->descriptor.object_type = object_type;
    result->descriptor.rights = object_type == BHARAT_CAP_OBJ_ENDPOINT
        ? BH_CAP_RIGHT_ENDPOINT_SEND
        : BH_CAP_RIGHT_READ | BH_CAP_RIGHT_WRITE | BH_CAP_RIGHT_EXECUTE;
    if (scope) {
        result->descriptor.scope = *scope;
    }
    result->descriptor.owner_principal_id = object_type == BHARAT_CAP_OBJ_ENDPOINT
        ? g_reply_owner_id
        : g_cap_owner_id;
    (void)required_rights;
    return BHARAT_CAP_OK;
}

const bharat_user_startup_t *bharat_runtime_get_startup(void) {
    return &g_startup;
}

void bharat_runtime_log(const char *message) {
    assert(message != NULL);
    g_runtime_log_calls++;
}

int bharat_bootstrap_report(uint32_t event, int32_t status) {
    (void)status;
    if (g_bootstrap_event_count < 4U) {
        g_bootstrap_events[g_bootstrap_event_count++] = event;
    }
    return 0;
}

static bh_msg_t authenticated_msg(const can_ipc_request_t *req,
                                  bharat_ipc_endpoint_t reply_cap,
                                  uint64_t sender_process_id) {
    bh_msg_t msg;
    memset(&msg, 0, sizeof(msg));
    msg.header.header_version = BHARAT_IPC_HEADER_VERSION_V1;
    msg.header.service_id = CAN_SVC_ENDPOINT_ID;
    msg.header.opcode = req->op;
    msg.header.payload_size = sizeof(*req);
    msg.header.message_id = 0xA55AU;
    msg.payload = req;
    msg.payload_size = sizeof(*req);
    msg.envelope.version = BH_IPC_RECEIVE_ENVELOPE_VERSION_V1;
    msg.envelope.struct_size = sizeof(msg.envelope);
    msg.envelope.valid_fields =
        BH_IPC_ENVELOPE_F_SENDER_PID |
        BH_IPC_ENVELOPE_F_SENDER_PROCESS_OBJECT |
        BH_IPC_ENVELOPE_F_BOOT_SESSION |
        BH_IPC_ENVELOPE_F_SERVICE_INCARNATION |
        BH_IPC_ENVELOPE_F_AUTHORITY_CAP |
        BH_IPC_ENVELOPE_F_REPLY_SEND_CAP |
        BH_IPC_ENVELOPE_F_MESSAGE_ID;
    msg.envelope.sender_pid = sender_process_id;
    msg.envelope.sender_process_object_id = sender_process_id;
    msg.envelope.boot_session_id = 0x1234U;
    msg.envelope.service_incarnation_id = 0x5678U;
    msg.envelope.authority_cap = 101U;
    msg.envelope.authority_object_type = BH_IPC_AUTHORITY_TYPE_DEVICE;
    msg.envelope.authority_rights = BH_CAP_RIGHT_READ | BH_CAP_RIGHT_WRITE;
    msg.envelope.reply_send_cap = (uint32_t)reply_cap;
    msg.envelope.message_id = msg.header.message_id;
    return msg;
}

int main(void) {
    can_service_init();

    bh_service_ctx_t ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.service_id = CAN_SVC_ENDPOINT_ID;
    ctx.boot_session_id = 0x1234U;
    ctx.incarnation_id = 0x5678U;
    bharat_cap_set_validate_backend_for_tests(validate_capability);

    can_ipc_request_t req;
    memset(&req, 0, sizeof(req));
    req.op = CAN_IPC_OP_INSTALL_GATEWAY_RULE;
    req.client_id = 1u;
    req.gateway.src_controller_id = 0u;
    req.gateway.dst_controller_id = 1u;
    req.gateway.filter.id = 0x120u;
    req.gateway.filter.mask = 0x7F0u;

    /* 1. Null ctx, null msg, null payload, and short payload rejected */
    assert(bh_service_handle_msg(NULL, NULL) == BHARAT_STATUS_ERR_INVALID_ARG);
    assert(bh_service_handle_msg(&ctx, NULL) == BHARAT_STATUS_ERR_INVALID_ARG);

    bh_msg_t msg;
    memset(&msg, 0, sizeof(msg));
    msg.payload = NULL;
    msg.payload_size = sizeof(req);
    assert(bh_service_handle_msg(&ctx, &msg) == BHARAT_STATUS_OK);

    msg.payload = &req;
    msg.payload_size = sizeof(req) - 1u;
    assert(bh_service_handle_msg(&ctx, &msg) == BHARAT_STATUS_OK);
    assert(g_send_calls == 0);

    /* 2. Legacy header capability/reply integers are never authority. */
    memset(&g_last_reply_resp, 0, sizeof(g_last_reply_resp));
    memset(&g_last_reply_hdr, 0, sizeof(g_last_reply_hdr));
    msg.header.header_version = BHARAT_IPC_HEADER_VERSION_V1;
    msg.header.service_id = CAN_SVC_ENDPOINT_ID;
    msg.header.opcode = CAN_IPC_OP_INSTALL_GATEWAY_RULE;
    msg.header.flags = BHARAT_IPC_FLAG_REPLY;
    msg.header.message_id = 0x1234ULL;
    msg.header.capability_transfer = 0xFFFFFFFFULL;
    msg.header.reply_endpoint = 7u;
    msg.payload = &req;
    msg.payload_size = sizeof(req);

    assert(bh_service_handle_msg(&ctx, &msg) == BHARAT_STATUS_OK);
    assert(g_send_calls == 0);

    /* 3. A kernel-authenticated request reaches dispatch and replies only to
     * the receiver-local reply capability, never the legacy header endpoint. */
    can_ipc_request_t register_req = {0};
    register_req.op = CAN_IPC_OP_REGISTER_CLIENT;
    register_req.client_id = 0xFFFFFFFFU;
    msg = authenticated_msg(&register_req, 91U, 0x100000001ULL);
    msg.header.reply_endpoint = 7U;
    msg.header.flags = BHARAT_IPC_FLAG_REPLY;
    assert(bh_service_handle_msg(&ctx, &msg) == BHARAT_STATUS_OK);
    assert(g_send_calls == 1);
    assert(g_last_reply_ep == 91U);
    assert(g_last_reply_hdr.opcode == CAN_IPC_OP_REGISTER_CLIENT);
    assert(g_last_reply_hdr.message_id == 0xA55AU);
    assert(g_last_reply_resp.status == 0);
    assert(g_last_reply_resp.register_res.client_id != 0U);
    assert(g_closed_cap_count == 2U);
    assert(g_closed_caps[0] == 91U && g_closed_caps[1] == 101U);
    const uint32_t wide_id_client = g_last_reply_resp.register_res.client_id;

    /* 4. 64-bit process IDs remain distinct and payload client IDs cannot
     * address another client's registration. */
    msg = authenticated_msg(&register_req, 92U, 1ULL);
    assert(bh_service_handle_msg(&ctx, &msg) == BHARAT_STATUS_OK);
    assert(g_last_reply_resp.status == 0);
    assert(g_last_reply_resp.register_res.client_id != wide_id_client);

    register_req.op = CAN_IPC_OP_QUERY_STATE;
    register_req.client_id = 0U;
    register_req.query.controller_id = 0U;
    msg = authenticated_msg(&register_req, 92U, 1ULL);
    assert(bh_service_handle_msg(&ctx, &msg) == BHARAT_STATUS_OK);
    assert(g_last_reply_resp.status == 0);

    can_ipc_request_t filter_req = {0};
    filter_req.op = CAN_IPC_OP_SUBSCRIBE_FILTER;
    filter_req.subscribe.filter.id = 0x120U;
    filter_req.subscribe.filter.mask = 0x7F0U;
    msg = authenticated_msg(&filter_req, 99U, 1ULL);
    assert(bh_service_handle_msg(&ctx, &msg) == BHARAT_STATUS_OK);
    assert(g_last_reply_resp.status == 0);
    filter_req.op = CAN_IPC_OP_UNSUBSCRIBE_FILTER;
    msg = authenticated_msg(&filter_req, 100U, 1ULL);
    assert(bh_service_handle_msg(&ctx, &msg) == BHARAT_STATUS_OK);
    assert(g_last_reply_resp.status == 0);

    register_req.client_id = wide_id_client;
    msg = authenticated_msg(&register_req, 93U, 1ULL);
    assert(bh_service_handle_msg(&ctx, &msg) == BHARAT_STATUS_OK);
    assert(g_last_reply_resp.status == -1);
    memset(&register_req, 0, sizeof(register_req));
    register_req.op = CAN_IPC_OP_REGISTER_CLIENT;

    /* 5. A transmitted frame is denied when no backend is registered. */
    can_ipc_request_t tx_req = {0};
    tx_req.op = CAN_IPC_OP_TRANSMIT_FRAME;
    tx_req.transmit.frame.controller_id = 0U;
    tx_req.transmit.frame.data_len = 1U;
    msg = authenticated_msg(&tx_req, 94U, 0x100000001ULL);
    assert(bh_service_handle_msg(&ctx, &msg) == BHARAT_STATUS_OK);
    assert(g_last_reply_resp.status == -1);
    tx_req.transmit.frame.id = 0x800U;
    msg = authenticated_msg(&tx_req, 94U, 0x100000001ULL);
    assert(bh_service_handle_msg(&ctx, &msg) == BHARAT_STATUS_OK);
    assert(g_last_reply_resp.status == -1);

    /* 6. Revoked authority fails closed and still releases transferred caps. */
    g_cap_status = BHARAT_CAP_REVOKED;
    msg = authenticated_msg(&register_req, 95U, 3ULL);
    assert(bh_service_handle_msg(&ctx, &msg) == BHARAT_STATUS_OK);
    assert(g_last_reply_resp.status == -1);
    g_cap_status = BHARAT_CAP_OK;
    g_cap_status = BHARAT_CAP_STALE;
    msg = authenticated_msg(&register_req, 95U, 3ULL);
    assert(bh_service_handle_msg(&ctx, &msg) == BHARAT_STATUS_OK);
    assert(g_last_reply_resp.status == -1);
    g_cap_status = BHARAT_CAP_OK;

    /* 7. Invalid, stale, and non-owned reply capabilities are never used. */
    g_send_calls = 0;
    g_reply_status = BHARAT_CAP_STALE;
    msg = authenticated_msg(&register_req, 95U, 3ULL);
    assert(bh_service_handle_msg(&ctx, &msg) == BHARAT_STATUS_OK);
    assert(g_send_calls == 0);
    g_reply_status = BHARAT_CAP_OK;
    g_reply_owner_id = 9U;
    msg = authenticated_msg(&register_req, 95U, 3ULL);
    assert(bh_service_handle_msg(&ctx, &msg) == BHARAT_STATUS_OK);
    assert(g_send_calls == 0);
    g_reply_owner_id = 0U;
    msg = authenticated_msg(&register_req, BHARAT_CAP_INVALID_HANDLE, 3ULL);
    assert(bh_service_handle_msg(&ctx, &msg) == BHARAT_STATUS_OK);
    assert(g_send_calls == 0);
    msg = authenticated_msg(&register_req, 95U, 3ULL);
    msg.envelope.struct_size--;
    assert(bh_service_handle_msg(&ctx, &msg) == BHARAT_STATUS_OK);
    assert(g_send_calls == 0);

    /* 8. No reply when the authenticated reply capability is absent. */
    g_send_calls = 0;
    msg.envelope.valid_fields &= ~BH_IPC_ENVELOPE_F_REPLY_SEND_CAP;
    msg.envelope.reply_send_cap = 0U;
    assert(bh_service_handle_msg(&ctx, &msg) == BHARAT_STATUS_OK);
    assert(g_send_calls == 0);

    /* 9. Invalid authority cannot be replaced by legacy header fields. */
    msg = authenticated_msg(&register_req, 96U, 4ULL);
    msg.envelope.valid_fields &= ~BH_IPC_ENVELOPE_F_AUTHORITY_CAP;
    msg.envelope.authority_cap = 0U;
    msg.header.flags = BHARAT_IPC_FLAG_REPLY;
    msg.header.reply_endpoint = 7U;
    assert(bh_service_handle_msg(&ctx, &msg) == BHARAT_STATUS_OK);
    assert(g_send_calls == 1);
    assert(g_last_reply_resp.status == -1);
    assert(g_last_reply_ep == 96U);

    /* 10. Header/envelope correlation mismatch and wrong authority types fail. */
    msg = authenticated_msg(&register_req, 97U, 5ULL);
    msg.header.message_id++;
    assert(bh_service_handle_msg(&ctx, &msg) == BHARAT_STATUS_OK);
    assert(g_last_reply_resp.status == -1);
    msg = authenticated_msg(&register_req, 98U, 6ULL);
    msg.envelope.authority_object_type = BH_IPC_AUTHORITY_TYPE_ENDPOINT;
    assert(bh_service_handle_msg(&ctx, &msg) == BHARAT_STATUS_OK);
    assert(g_last_reply_resp.status == -1);
    msg = authenticated_msg(&register_req, 98U, 6ULL);
    msg.envelope.boot_session_id++;
    assert(bh_service_handle_msg(&ctx, &msg) == BHARAT_STATUS_OK);
    assert(g_last_reply_resp.status == -1);
    msg = authenticated_msg(&register_req, 98U, 6ULL);
    msg.envelope.service_incarnation_id++;
    assert(bh_service_handle_msg(&ctx, &msg) == BHARAT_STATUS_OK);
    assert(g_last_reply_resp.status == -1);
    g_cap_owner_id = 7U;
    msg = authenticated_msg(&register_req, 98U, 6ULL);
    assert(bh_service_handle_msg(&ctx, &msg) == BHARAT_STATUS_OK);
    assert(g_last_reply_resp.status == -1);
    g_cap_owner_id = 0U;
    msg = authenticated_msg(&tx_req, 98U, 6ULL);
    msg.envelope.authority_rights = BH_CAP_RIGHT_READ;
    assert(bh_service_handle_msg(&ctx, &msg) == BHARAT_STATUS_OK);
    assert(g_last_reply_resp.status == -1);
    msg = authenticated_msg(&register_req, 98U, 6ULL);
    msg.envelope.valid_fields &= ~BH_IPC_ENVELOPE_F_MESSAGE_ID;
    assert(bh_service_handle_msg(&ctx, &msg) == BHARAT_STATUS_OK);
    assert(g_last_reply_resp.status == 0);
    assert(g_last_reply_hdr.message_id == msg.header.message_id);
    msg = authenticated_msg(&register_req, 98U, 6ULL);
    msg.envelope.reply_send_cap = msg.envelope.authority_cap;
    assert(bh_service_handle_msg(&ctx, &msg) == BHARAT_STATUS_OK);
    assert(g_last_reply_resp.status == -1);

    /* 11. Transferred capabilities remain tracked after close backpressure and
     * are retried on the next dispatch without a spin loop. */
    uint32_t close_start = g_closed_cap_count;
    g_close_status = BHARAT_IPC_STATUS_ERR_BUSY;
    msg = authenticated_msg(&register_req, 111U, 11ULL);
    assert(bh_service_handle_msg(&ctx, &msg) == BHARAT_STATUS_OK);
    assert(g_closed_cap_count == close_start + 2U);
    g_close_status = BHARAT_IPC_STATUS_OK;
    memset(&msg, 0, sizeof(msg));
    assert(bh_service_handle_msg(&ctx, &msg) == BHARAT_STATUS_OK);
    assert(g_closed_cap_count == close_start + 4U);
    assert(g_closed_caps[close_start + 2U] == 111U);
    assert(g_closed_caps[close_start + 3U] == 101U);

    /* 12. A non-retryable close error is surfaced and retained for cleanup. */
    close_start = g_closed_cap_count;
    g_close_status = BHARAT_IPC_STATUS_ERR_PERM;
    msg = authenticated_msg(&register_req, 112U, 12ULL);
    assert(bh_service_handle_msg(&ctx, &msg) == BHARAT_STATUS_ERR_INTERNAL);
    assert(g_closed_cap_count == close_start + 2U);
    g_close_status = BHARAT_IPC_STATUS_OK;
    memset(&msg, 0, sizeof(msg));
    assert(bh_service_handle_msg(&ctx, &msg) == BHARAT_STATUS_OK);
    assert(g_closed_caps[close_start + 2U] == 112U);
    assert(g_closed_caps[close_start + 3U] == 101U);

    /* 13. Bootstrap lacks trusted service process/incarnation identity, so
     * canmgr must fail startup without reporting readiness or entering IPC. */
    memset(&g_startup, 0, sizeof(g_startup));
    g_startup.abi_version = 1U;
    g_startup.struct_size = sizeof(g_startup);
    g_startup.bootstrap.abi_version = 1U;
    g_startup.bootstrap.struct_size = sizeof(g_startup.bootstrap);
    g_startup.bootstrap.boot_session_id = 0x1234U;
    g_startup.bootstrap.service_receive_endpoint = 42U;
    g_bootstrap_event_count = 0U;
    g_runtime_log_calls = 0;
    can_service_loop();
    assert(g_bootstrap_event_count == 1U);
    assert(g_bootstrap_events[0] == BH_BOOTSTRAP_EVENT_FAILED);
    assert(g_runtime_log_calls == 1);

    bharat_cap_set_validate_backend_for_tests(NULL);
    g_send_calls = 0;
    msg = authenticated_msg(&register_req, 99U, 10ULL);
    assert(bh_service_handle_msg(&ctx, &msg) == BHARAT_STATUS_OK);
    assert(g_send_calls == 0);

    printf("PASS: test_can_service_runtime\n");
    return 0;
}
