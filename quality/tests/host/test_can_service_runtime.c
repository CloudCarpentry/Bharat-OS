#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "can_service.h"
#include <bharat/service/service_runtime.h>

/* Test stubs for service_runtime / IPC transport (simulation only). */
static int g_send_calls = 0;
static bharat_ipc_endpoint_t g_last_reply_ep = BHARAT_CAP_INVALID_HANDLE;
static bharat_ipc_msg_header_t g_last_reply_hdr;
static can_ipc_response_t g_last_reply_resp;

static bharat_ipc_endpoint_t g_next_ep = BHARAT_CAP_INVALID_HANDLE;
static int g_create_ep_calls = 0;
static int g_service_main_calls = 0;
static bh_service_start_info_t g_last_start_info;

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

bharat_ipc_endpoint_t service_runtime_create_endpoint(bharat_service_id_t service_id,
                                                      uint32_t flags) {
    (void)service_id;
    (void)flags;
    g_create_ep_calls++;
    return g_next_ep;
}

int bh_service_main(const bh_service_start_info_t *info) {
    g_service_main_calls++;
    if (info) {
        g_last_start_info = *info;
    }
    return 0;
}

int main(void) {
    can_service_init();

    bh_service_ctx_t ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.service_id = CAN_SVC_ENDPOINT_ID;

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
    assert(bh_service_handle_msg(&ctx, &msg) == BHARAT_STATUS_ERR_LENGTH);

    msg.payload = &req;
    msg.payload_size = sizeof(req) - 1u;
    assert(bh_service_handle_msg(&ctx, &msg) == BHARAT_STATUS_ERR_LENGTH);
    assert(g_send_calls == 0);

    /* 2. Valid size without authenticated kernel envelope MUST fail closed
     * even when legacy header.capability_transfer and req.client_id are set. */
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
    assert(g_send_calls == 1);
    assert(g_last_reply_ep == 7u);
    assert(g_last_reply_hdr.header_version == BHARAT_IPC_HEADER_VERSION_V1);
    assert(g_last_reply_hdr.service_id == CAN_SVC_ENDPOINT_ID);
    assert(g_last_reply_hdr.opcode == CAN_IPC_OP_INSTALL_GATEWAY_RULE);
    assert(g_last_reply_hdr.message_id == 0x1234ULL);
    assert(g_last_reply_hdr.payload_size == sizeof(can_ipc_response_t));
    assert(g_last_reply_resp.status == -1);

    /* 3. No reply sent when BHARAT_IPC_FLAG_REPLY is unset or reply_endpoint is invalid */
    g_send_calls = 0;
    msg.header.flags = 0u;
    assert(bh_service_handle_msg(&ctx, &msg) == BHARAT_STATUS_OK);
    assert(g_send_calls == 0);

    msg.header.flags = BHARAT_IPC_FLAG_REPLY;
    msg.header.reply_endpoint = BHARAT_CAP_INVALID_HANDLE;
    assert(bh_service_handle_msg(&ctx, &msg) == BHARAT_STATUS_OK);
    assert(g_send_calls == 0);

    /* 4. can_service_loop() aborts before bh_service_main() when endpoint creation fails */
    g_next_ep = BHARAT_CAP_INVALID_HANDLE;
    can_service_loop();
    assert(g_create_ep_calls == 1);
    assert(g_service_main_calls == 0);

    /* 5. can_service_loop() enters bh_service_main() with the created endpoint */
    g_next_ep = 42u;
    can_service_loop();
    assert(g_create_ep_calls == 2);
    assert(g_service_main_calls == 1);
    assert(g_last_start_info.service_id == CAN_SVC_ENDPOINT_ID);
    assert(g_last_start_info.endpoint == 42u);
    assert(g_last_start_info.service_name != NULL &&
           strcmp(g_last_start_info.service_name, "canmgr") == 0);

    printf("PASS: test_can_service_runtime\n");
    return 0;
}
