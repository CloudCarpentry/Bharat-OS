/* SPDX-License-Identifier: MIT */
#include "system_info.h"

#include <bharat/namesvc/client.h>
#include <bharat/runtime/runtime.h>
#include <ipc_user.h>

/* Not the endpoint of the process manager itself, which can start and end programs */
static uint32_t g_receive_cap;

void bh_pm_system_info_start(void) {
    uint32_t send_cap = 0U;
    uint32_t receive_cap = 0U;
    if (ipc_endpoint_create(&send_cap, &receive_cap) == 0 &&
        namesvc_register(BH_SYSTEM_INFO_NAME, BHARAT_SERVICE_SYSTEM_INFO_V1, send_cap,
                         BH_SYSTEM_INFO_VERSION, 0) == NAMESVC_STATUS_OK) {
        g_receive_cap = receive_cap;
        bharat_runtime_log("PROCESS_MANAGER: SYSTEM_INFO_READY\n");
    } else {
        bharat_runtime_log("PROCESS_MANAGER: NO_SYSTEM_INFO\n");
    }
}

bool bh_pm_system_info_serve(void) {
    bharat_ipc_msg_header_t header = {0};
    bharat_system_info_v1_QuerySystemReq_t request = {0};
    bh_ipc_receive_envelope_v1_t envelope = {0};
    if (g_receive_cap == 0U ||
        bharat_ipc_recv_envelope_ex(g_receive_cap, &header, &request, sizeof(request), 0U, &envelope) !=
            BHARAT_IPC_STATUS_OK) return false;

    bh_system_info_response_t response;
    const uint32_t size = bh_pm_system_info_answer(&header, &request, &response);
    if (size != 0U && envelope.reply_send_cap != 0U) {
        const bharat_ipc_msg_header_t answer = {
            .header_version = BHARAT_IPC_HEADER_VERSION_V1, .service_id = BHARAT_SERVICE_SYSTEM_INFO_V1,
            .interface_version = BH_SYSTEM_INFO_VERSION, .opcode = header.opcode,
            .message_id = header.message_id, .payload_size = size};
        /* Does not wait: a client that is not ready goes without it */
        (void)bharat_ipc_send_ex(envelope.reply_send_cap, &answer, &response, 0U);
    }
    if (envelope.authority_cap != 0U) (void)bharat_ipc_endpoint_close(envelope.authority_cap);
    if (envelope.reply_send_cap != 0U) (void)bharat_ipc_endpoint_close(envelope.reply_send_cap);
    return true;
}
