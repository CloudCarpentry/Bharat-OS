#include "broker.h"

#include <bharat/namesvc/client.h>
#include <bharat/runtime/runtime.h>
#include <bharat/syscalls.h>
#include <bharat/uapi/init/bootstrap.h>
#include <bharat/uapi/system/memory.h>
#include <bharat/vm/memory.h>
#include <ipc_user.h>

/* Places in this program that nothing else uses */
#define SCREEN_ADDRESS 0x60000000ULL
#define BUFFER_ADDRESS 0x70000000ULL

static uint32_t self_process(void) {
    const bharat_user_startup_t *startup = bharat_runtime_get_startup();
    return startup ? (uint32_t)startup->bootstrap.self_process_cap : 0U;
}

bool bh_broker_memory_open(uint32_t slot, uint64_t length, uint32_t *out_cap, const void **out) {
    void *address = NULL;
    if (bh_shared_create(self_process(), length, out_cap) != 0) return false;
    if (bh_shared_map(self_process(), *out_cap, BUFFER_ADDRESS + slot * BH_MEMORY_MAX_LENGTH,
                      length, BH_VM_PROT_READ, &address) != 0) {
        (void)bh_shared_close(*out_cap);
        return false;
    }
    *out = address;
    return true;
}

void bh_broker_memory_close(uint32_t cap) {
    if (bh_shared_close(cap) != 0) bharat_runtime_log("DISPLAY_BROKER: BUFFER_NOT_CLOSED\n");
}

bool bh_broker_map_screen(uint32_t cap, uint64_t length, void **out) {
    const bool mapped = bh_shared_map(self_process(), cap, SCREEN_ADDRESS, length,
                                      BH_VM_PROT_READ | BH_VM_PROT_WRITE, out) == 0;
    bharat_runtime_log(mapped ? "DISPLAY_BROKER: SCREEN_MAPPED\n"
                              : "DISPLAY_BROKER: SCREEN_NOT_MAPPED\n");
    return mapped;
}

static void broker_loop(bharat_ipc_endpoint_t endpoint) {
    static bh_broker_answer_t served;
    bharat_ipc_answer_t answer = {0};
    for (;;) {
        bharat_ipc_msg_header_t header = {0};
        bh_broker_request_t request = {0};
        bh_ipc_receive_envelope_v1_t envelope = {0};
        const int32_t status = bharat_ipc_answer_and_recv(
            &answer, endpoint, &header, &request, sizeof(request), UINT64_MAX, &envelope);
        answer = (bharat_ipc_answer_t){0};
        if (status != BHARAT_IPC_STATUS_OK) {
            bharat_sched_yield();
            continue;
        }
        bh_broker_serve(&header, &request, &envelope, &served);
        if (envelope.authority_cap != 0U && !served.kept_authority)
            (void)bh_shared_close(envelope.authority_cap);
        if (envelope.reply_send_cap == 0U) continue;
        answer = (bharat_ipc_answer_t){
            .reply_cap = envelope.reply_send_cap,
            .header = {.header_version = BHARAT_IPC_HEADER_VERSION_V1,
                       .service_id = BH_DISPLAY_BROKER_SERVICE_ID,
                       .interface_version = BH_DISPLAY_BROKER_VERSION,
                       .opcode = header.opcode, .message_id = header.message_id,
                       .status = served.status, .payload_size = served.size},
            .payload = &served.response, .cap_to_send = served.cap_to_send,
            /* The kernel maps only what may also be passed on. Closing the broker's own
             * capability ends the access of everyone who got it. */
            .cap_send_rights = served.cap_to_send != 0U
                                   ? BH_CAP_RIGHT_MEMORY_MAP | BH_CAP_RIGHT_DELEGATE : 0U};
    }
}

int main(void) {
    uint32_t send_cap = 0U;
    uint32_t receive_cap = 0U;
    bh_broker_init();
    if (ipc_endpoint_create(&send_cap, &receive_cap) != 0) {
        (void)bharat_bootstrap_report(BH_BOOTSTRAP_EVENT_FAILED, BHARAT_STATUS_ERR_NO_MEMORY);
        return 1;
    }
    if (bharat_bootstrap_report(BH_BOOTSTRAP_EVENT_BOUND, 0) != 0) return 1;
    if (namesvc_register(BH_DISPLAY_BROKER_NAME, BH_DISPLAY_BROKER_SERVICE_ID, send_cap,
                         BH_DISPLAY_BROKER_VERSION, 0) != NAMESVC_STATUS_OK) {
        (void)bharat_bootstrap_report(BH_BOOTSTRAP_EVENT_FAILED, BHARAT_IPC_STATUS_ERR_ENDPOINT);
        return 1;
    }
    bharat_runtime_log("DISPLAY_BROKER: READY\n");
    if (bharat_bootstrap_report(BH_BOOTSTRAP_EVENT_READY, 0) != 0) return 1;
    broker_loop(receive_cap);
    return 0;
}
