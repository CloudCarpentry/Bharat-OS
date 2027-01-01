#include "broker.h"
#include "windows.h"

#include <bharat/namesvc/client.h>
#include <bharat/runtime/runtime.h>
#include <bharat/syscalls.h>
#include <bharat/uapi/init/bootstrap.h>
#include <bharat/uapi/system/memory.h>
#include <bharat/vm/memory.h>
#include <ipc_user.h>

/* Places in this program that nothing else uses */
#define SCREEN_ADDRESS 0x60000000ULL
#define GPU_REGISTERS_ADDRESS 0x6F000000ULL /* the picture of a GPU is shorter than that */
#define BUFFER_ADDRESS 0x70000000ULL
#define CONTENT_ADDRESS 0x78000000ULL

#define PIECES (BH_BROKER_CONTENT_MAX / BH_MEMORY_MAX_LENGTH)
#define TICK_NS 8000000ULL /* how often the mouse is read, at most */
#define IDLE_TICKS 10U     /* and at least, in ticks of the scheduler */
#define CHECK_TICKS 250U   /* how often it is seen that a program has ended */
#define INPUT_TICKS 100U

static uint32_t self_process(void) {
    const bharat_user_startup_t *startup = bharat_runtime_get_startup();
    return startup ? (uint32_t)startup->bootstrap.self_process_cap : 0U;
}

static void *open_memory(uint64_t address, uint64_t length, uint32_t protection, uint32_t *out_cap) {
    void *mapped = NULL;
    if (bh_shared_create(self_process(), length, out_cap) != 0) return NULL;
    if (bh_shared_map(self_process(), *out_cap, address, length, protection, &mapped) == 0)
        return mapped;
    (void)bh_shared_close(*out_cap);
    return NULL;
}

/* Both: closing ends the access of everyone, and unmapping frees the address */
static void close_memory(uint64_t address, uint64_t length, uint32_t cap) {
    if (bh_shared_unmap(self_process(), (const void *)(uintptr_t)address, length) != 0 ||
        bh_shared_close(cap) != 0) bharat_runtime_log("DISPLAY_BROKER: MEMORY_NOT_CLOSED\n");
}

bool bh_broker_buffer_open(uint32_t slot, uint64_t length, uint32_t *out_cap, const void **out) {
    *out = open_memory(BUFFER_ADDRESS + slot * BH_MEMORY_MAX_LENGTH, length, BH_VM_PROT_READ, out_cap);
    return *out != NULL;
}

void bh_broker_buffer_close(uint32_t slot, uint32_t cap, uint64_t length) {
    close_memory(BUFFER_ADDRESS + slot * BH_MEMORY_MAX_LENGTH, length, cap);
}

/* The content of a window is larger than one memory object can be, so it has several, one
 * behind the other */
static uint32_t g_pieces[BH_WINDOWS_MAX][PIECES];

static uint64_t piece_address(uint32_t slot, uint32_t piece) {
    return CONTENT_ADDRESS + (uint64_t)slot * BH_BROKER_CONTENT_MAX +
           (uint64_t)piece * BH_MEMORY_MAX_LENGTH;
}

uint32_t *bh_broker_content_open(uint32_t slot, uint64_t length) {
    for (uint32_t i = 0; (uint64_t)i * BH_MEMORY_MAX_LENGTH < length; ++i) {
        if (open_memory(piece_address(slot, i), BH_MEMORY_MAX_LENGTH,
                        BH_VM_PROT_READ | BH_VM_PROT_WRITE, &g_pieces[slot][i]) == NULL) {
            g_pieces[slot][i] = 0U;
            bh_broker_content_close(slot);
            return NULL;
        }
    }
    return (uint32_t *)(uintptr_t)piece_address(slot, 0U);
}

void bh_broker_content_close(uint32_t slot) {
    for (uint32_t i = 0; i < PIECES && g_pieces[slot][i] != 0U; ++i) {
        close_memory(piece_address(slot, i), BH_MEMORY_MAX_LENGTH, g_pieces[slot][i]);
        g_pieces[slot][i] = 0U;
    }
}

bool bh_broker_map_screen(uint32_t cap, uint64_t length, void **out) {
    const bool mapped = bh_shared_map(self_process(), cap, SCREEN_ADDRESS, length,
                                      BH_VM_PROT_READ | BH_VM_PROT_WRITE, out) == 0;
    bharat_runtime_log(mapped ? "DISPLAY_BROKER: SCREEN_MAPPED\n"
                              : "DISPLAY_BROKER: SCREEN_NOT_MAPPED\n");
    return mapped;
}

bool bh_broker_map_gpu_registers(uint32_t cap, uint64_t length, void **out) {
    return length <= BUFFER_ADDRESS - GPU_REGISTERS_ADDRESS &&
           bh_shared_map(self_process(), cap, GPU_REGISTERS_ADDRESS, length,
                         BH_VM_PROT_READ | BH_VM_PROT_WRITE, out) == 0;
}

/* The endpoint is closed with the last capability of the program */
bool bh_broker_client_has_ended(uint32_t life_cap) {
    return bh_shared_invoke(life_cap, BH_ENDPOINT_OP_PROBE, NULL, NULL) != 0;
}

/* If the endpoint is full, the client has not even seen the last message, or does not want any */
void bh_broker_tell_client(uint32_t life_cap) {
    const bharat_ipc_msg_header_t header = {.header_version = BHARAT_IPC_HEADER_VERSION_V1,
                                            .service_id = BH_DISPLAY_BROKER_SERVICE_ID,
                                            .interface_version = BH_DISPLAY_BROKER_VERSION,
                                            .opcode = BH_WINDOW_EVENTS_WAITING};
    (void)bharat_ipc_send_ex(life_cap, &header, NULL, 0U);
}

void bh_broker_close_life(uint32_t life_cap) { (void)bharat_ipc_endpoint_close(life_cap); }

static uint32_t g_send_cap;
static bool g_input_tells;    /* the input service says when it has events */
static bool g_input_waiting;  /* it has, or did not answer the last time */

/* The first program that reads is the only one that may, so this makes the broker the reader */
static bool ask_to_be_told(bharat_ipc_endpoint_t input) {
    const bharat_ipc_msg_header_t header = {.header_version = BHARAT_IPC_HEADER_VERSION_V1,
                                            .service_id = BHARAT_SERVICE_INPUTMGR_V1,
                                            .interface_version = BH_INPUT_SERVICE_INTERFACE_VERSION,
                                            .opcode = BH_INPUT_SERVICE_OP_NOTIFY_READER,
                                            .capability_transfer = g_send_cap};
    bharat_ipc_msg_header_t answer = {0};
    return bharat_ipc_call_cap_ex(input, &header, NULL, BH_CAP_RIGHT_ENDPOINT_SEND, &answer, NULL,
                                  0U, INPUT_TICKS) == BHARAT_IPC_STATUS_OK &&
           answer.status == BHARAT_IPC_STATUS_OK;
}

uint32_t bh_broker_read_input(bh_input_service_event_t *out) {
    static bharat_ipc_endpoint_t input = BHARAT_CAP_INVALID_HANDLE;
    static bool gave_up;
    if (gave_up || (g_input_tells && !g_input_waiting)) return 0U;
    g_input_waiting = false;
    if (input == BHARAT_CAP_INVALID_HANDLE) {
        /* init starts the service before it provides the screen, so it is there or never */
        bharat_service_id_t service = 0;
        uint32_t version = 0;
        if (namesvc_lookup(BH_INPUT_SERVICE_NAME, &service, &input, &version) != NAMESVC_STATUS_OK ||
            service != BHARAT_SERVICE_INPUTMGR_V1 || version != BH_INPUT_SERVICE_INTERFACE_VERSION) {
            bharat_runtime_log("DISPLAY_BROKER: NO_INPUT_SERVICE\n");
            gave_up = true;
            return 0U;
        }
        g_input_tells = ask_to_be_told(input);
        if (!g_input_tells) bharat_runtime_log("DISPLAY_BROKER: INPUT_IS_ASKED\n");
    }
    const bh_input_service_drain_request_t request = {.max_events = BH_INPUT_SERVICE_MAX_EVENTS};
    const bharat_ipc_msg_header_t header = {.header_version = BHARAT_IPC_HEADER_VERSION_V1,
                                            .service_id = BHARAT_SERVICE_INPUTMGR_V1,
                                            .interface_version = BH_INPUT_SERVICE_INTERFACE_VERSION,
                                            .opcode = BH_INPUT_SERVICE_OP_DRAIN,
                                            .payload_size = sizeof(request)};
    bh_input_service_drain_response_t response = {0};
    bharat_ipc_msg_header_t answer = {0};
    const int32_t status = bharat_ipc_call_ex(input, &header, &request, &answer, &response,
                                              sizeof(response), INPUT_TICKS);
    if (status != BHARAT_IPC_STATUS_OK || answer.status != BHARAT_IPC_STATUS_OK ||
        answer.payload_size != sizeof(response) ||
        response.event_count > BH_INPUT_SERVICE_MAX_EVENTS) {
        /* A service that has ended does not come back, and one that is slow does */
        if (status != BHARAT_IPC_STATUS_ERR_TIMEOUT && status != BHARAT_IPC_STATUS_ERR_BUSY) {
            bharat_runtime_log("DISPLAY_BROKER: INPUT_LOST\n");
            gave_up = true;
        }
        g_input_waiting = !gave_up;
        return 0U;
    }
    g_input_waiting = response.event_count == BH_INPUT_SERVICE_MAX_EVENTS;
    for (uint32_t i = 0; i < response.event_count; ++i) out[i] = response.events[i];
    return response.event_count;
}

uint64_t bh_broker_now_ns(void) {
    static uint64_t last;
    uint64_t now = 0U;
    /* A wait must end without a clock too */
    last = bharat_runtime_now_ns(&now) == 0 ? now : last + 1000000U;
    return last;
}

void bh_broker_log(const char *line) { bharat_runtime_log(line); }

/* How long the broker may sleep if nobody sends a message */
static uint64_t ticks_to_sleep(void) {
    if (bh_broker_show() || g_input_waiting) return 1U;
    if (!g_input_tells) return IDLE_TICKS;
    return bh_broker_has_windows() ? CHECK_TICKS : UINT64_MAX;
}

static void broker_loop(bharat_ipc_endpoint_t endpoint) {
    static bh_broker_answer_t served;
    bharat_ipc_answer_t answer = {0};
    uint64_t ticked = 0U;
    for (;;) {
        bharat_ipc_msg_header_t header = {0};
        bh_broker_request_t request = {0};
        bh_ipc_receive_envelope_v1_t envelope = {0};
        bh_broker_tell_clients();
        const uint64_t ticks = ticks_to_sleep();
        const int32_t status = bharat_ipc_answer_and_recv(
            &answer, endpoint, &header, &request, sizeof(request), ticks, &envelope);
        answer = (bharat_ipc_answer_t){0};
        const bool from_input = status == BHARAT_IPC_STATUS_OK && envelope.reply_send_cap == 0U &&
                                header.service_id == BHARAT_SERVICE_INPUTMGR_V1;
        if (from_input) g_input_waiting = true;
        if (bh_broker_now_ns() - ticked >= TICK_NS) {
            bh_broker_tick();
            ticked = bh_broker_now_ns();
        }
        if (status != BHARAT_IPC_STATUS_OK) {
            bharat_sched_yield();
            continue;
        }
        if (from_input) continue;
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
    g_send_cap = send_cap;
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
