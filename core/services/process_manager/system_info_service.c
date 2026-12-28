/* SPDX-License-Identifier: MIT */
#include "system_info.h"

#include <bharat/namesvc/client.h>
#include <bharat/runtime/runtime.h>
#include <bharat/uapi/init/bootstrap.h>
#include <ipc_user.h>
#include <thread_user.h>

/* Not the endpoint of the process manager itself, which can start and end programs */
static uint32_t g_receive_cap;
static bh_thread_lock_t g_table_lock;
static uint8_t g_stack[16384] __attribute__((aligned(16)));

static uint32_t self_process(void) {
    const bharat_user_startup_t *startup = bharat_runtime_get_startup();
    return startup ? (uint32_t)startup->bootstrap.self_process_cap : 0U;
}

void bh_pm_table_lock(void) { bh_thread_lock(self_process(), &g_table_lock); }
void bh_pm_table_unlock(void) { bh_thread_unlock(self_process(), &g_table_lock); }

static void serve(const bharat_ipc_msg_header_t *header,
                  const bharat_system_info_v1_QuerySystemReq_t *request,
                  const bh_ipc_receive_envelope_v1_t *envelope) {
    bh_system_info_response_t response;
    const uint32_t size = bh_pm_system_info_answer(header, request, &response);
    if (size != 0U && envelope->reply_send_cap != 0U) {
        const bharat_ipc_msg_header_t answer = {
            .header_version = BHARAT_IPC_HEADER_VERSION_V1, .service_id = BHARAT_SERVICE_SYSTEM_INFO_V1,
            .interface_version = BH_SYSTEM_INFO_VERSION, .opcode = header->opcode,
            .message_id = header->message_id, .payload_size = size};
        /* Does not wait: a client that is not ready goes without it */
        (void)bharat_ipc_send_ex(envelope->reply_send_cap, &answer, &response, 0U);
    }
    if (envelope->authority_cap != 0U) (void)bharat_ipc_endpoint_close(envelope->authority_cap);
    if (envelope->reply_send_cap != 0U) (void)bharat_ipc_endpoint_close(envelope->reply_send_cap);
}

static void answer_questions(void *unused) {
    (void)unused;
    for (;;) {
        bharat_ipc_msg_header_t header = {0};
        bharat_system_info_v1_QuerySystemReq_t request = {0};
        bh_ipc_receive_envelope_v1_t envelope = {0};
        if (bharat_ipc_recv_envelope_ex(g_receive_cap, &header, &request, sizeof(request),
                                        UINT64_MAX, &envelope) == BHARAT_IPC_STATUS_OK) {
            serve(&header, &request, &envelope);
        } else {
            bharat_sched_yield();
        }
    }
}

void bh_pm_system_info_start(void) {
    uint32_t send_cap = 0U;
    uint64_t thread = 0U;
    if (ipc_endpoint_create(&send_cap, &g_receive_cap) == 0 &&
        bh_thread_run(self_process(), answer_questions, NULL, g_stack, sizeof(g_stack), 0U, 0U,
                      &thread) == 0 &&
        namesvc_register(BH_SYSTEM_INFO_NAME, BHARAT_SERVICE_SYSTEM_INFO_V1, send_cap,
                         BH_SYSTEM_INFO_VERSION, 0) == NAMESVC_STATUS_OK) {
        bharat_runtime_log("PROCESS_MANAGER: SYSTEM_INFO_READY\n");
    } else {
        bharat_runtime_log("PROCESS_MANAGER: NO_SYSTEM_INFO\n");
    }
}
