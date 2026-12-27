#include "service.h"

#include <bharat/namesvc/client.h>
#include <bharat/runtime/runtime.h>
#include <bharat/syscalls.h>
#include <bharat/uapi/bootstrap/service_launch.h>
#include <bharat/uapi/init/bootstrap.h>
#include <bharat/vm/memory.h>
#include <ipc_user.h>

/* A place in this program that nothing else uses */
#define DEVICE_ADDRESS 0x60000000ULL
/* How often a device without an interrupt is asked */
#define ASK_TICKS 10U
#define DEVICE_ADDRESS_STEP 0x100000ULL

bool bh_input_map(uint32_t place, uint32_t cap, uint64_t length, void **out) {
    const bharat_user_startup_t *startup = bharat_runtime_get_startup();
    return startup != NULL && length <= DEVICE_ADDRESS_STEP &&
           bh_shared_map((uint32_t)startup->bootstrap.self_process_cap, cap,
                         DEVICE_ADDRESS + place * DEVICE_ADDRESS_STEP, length,
                         BH_VM_PROT_READ | BH_VM_PROT_WRITE, out) == 0;
}

uint64_t bh_input_now(void) {
    static uint64_t last;
    uint64_t now = 0U;
    /* A wait must end without a clock too */
    last = bharat_runtime_now_ns(&now) == 0 ? now : last + 1000000U;
    return last;
}

void bh_input_log(const char *line) { bharat_runtime_log(line); }

static uint32_t g_receive_cap;

bool bh_input_ask_interrupt(uint32_t registers_cap) {
    return bh_shared_invoke(registers_cap, BH_DEVICE_OP_NOTIFY_INTERRUPT,
                            (const void *)(uintptr_t)g_receive_cap, NULL) == 0;
}

bool bh_input_tell_reader(uint32_t reader_cap) {
    const bharat_ipc_msg_header_t header = {.header_version = BHARAT_IPC_HEADER_VERSION_V1,
                                            .service_id = BHARAT_SERVICE_INPUTMGR_V1,
                                            .interface_version = BH_INPUT_SERVICE_INTERFACE_VERSION,
                                            .opcode = BH_INPUT_SERVICE_EVENTS_WAITING};
    return bharat_ipc_send_ex(reader_cap, &header, NULL, 0U) == BHARAT_IPC_STATUS_OK;
}

static void service_loop(bharat_ipc_endpoint_t endpoint) {
    static bh_input_answer_t served;
    bharat_ipc_answer_t answer = {0};
    for (;;) {
        bharat_ipc_msg_header_t header = {0};
        bh_input_request_t request = {0};
        bh_ipc_receive_envelope_v1_t envelope = {0};
        const uint64_t ticks = bh_input_service_tick() ? ASK_TICKS : UINT64_MAX;
        const int32_t status = bharat_ipc_answer_and_recv(
            &answer, endpoint, &header, &request, sizeof(request), ticks, &envelope);
        answer = (bharat_ipc_answer_t){0};
        if (status == BHARAT_IPC_STATUS_NOTIFIED) {
            bh_input_service_interrupted();
            continue;
        }
        if (status != BHARAT_IPC_STATUS_OK) {
            bharat_sched_yield();
            continue;
        }
        bh_input_service_serve(&header, &request, &envelope, &served);
        if (envelope.authority_cap != 0U && !served.kept_authority)
            (void)bh_shared_close(envelope.authority_cap);
        if (envelope.reply_send_cap == 0U) continue;
        answer = (bharat_ipc_answer_t){
            .reply_cap = envelope.reply_send_cap,
            .header = {.header_version = BHARAT_IPC_HEADER_VERSION_V1,
                       .service_id = BHARAT_SERVICE_INPUTMGR_V1,
                       .interface_version = BH_INPUT_SERVICE_INTERFACE_VERSION,
                       .opcode = header.opcode, .message_id = header.message_id,
                       .status = served.status, .payload_size = served.size},
            .payload = &served.response};
    }
}

int main(void) {
    uint32_t send_cap = 0U;
    uint32_t receive_cap = 0U;
    bh_input_service_init();
    if (ipc_endpoint_create(&send_cap, &receive_cap) != 0) {
        (void)bharat_bootstrap_report(BH_BOOTSTRAP_EVENT_FAILED, BHARAT_STATUS_ERR_NO_MEMORY);
        return 1;
    }
    g_receive_cap = receive_cap;
    if (bharat_bootstrap_report(BH_BOOTSTRAP_EVENT_BOUND, 0) != 0) return 1;
    if (namesvc_register(BH_INPUT_SERVICE_NAME, BHARAT_SERVICE_INPUTMGR_V1, send_cap,
                         BH_INPUT_SERVICE_INTERFACE_VERSION, 0) != NAMESVC_STATUS_OK) {
        (void)bharat_bootstrap_report(BH_BOOTSTRAP_EVENT_FAILED, BHARAT_IPC_STATUS_ERR_ENDPOINT);
        return 1;
    }
    bharat_runtime_log("INPUT: READY\n");
    if (bharat_bootstrap_report(BH_BOOTSTRAP_EVENT_READY, 0) != 0) return 1;
    service_loop(receive_cap);
    return 0;
}
