/* SPDX-License-Identifier: MIT */
#include "bharat/system_info/client.h"

#include <stddef.h>
#include <bharat/ipc/ipc.h>
#include <bharat/namesvc/client.h>
#include <bharat/uapi/capability/rights.h>
#include <bharat/uapi/services/service_ids.h>
#include <bharat/uapi/system_info/system_info_v1.h>
#include <ipc_user.h>

#define ROUND_MS 1000U     /* from one complete answer to the next question */
#define NEXT_MS 10U        /* until it looks again for an answer that takes long */
#define ANSWER_TICKS 1U    /* most answers are there sooner, so a round needs one wake-up */
#define ANSWER_MS 2000U    /* after this the question is lost */
#define NO_SERVICE_MS 5000U

typedef union {
    bharat_system_info_v1_QuerySystemResp_t system;
    bharat_system_info_v1_QueryProgramResp_t program;
    bharat_system_info_v1_QueryDeviceResp_t device;
    bharat_system_info_v1_QueryBootEventResp_t event;
} answer_t;

static struct {
    uint32_t service, send_cap, receive_cap;
    uint64_t message;     /* number of the last question */
    bool asked;           /* and no answer yet */
    uint32_t asked_at;
    uint32_t operation;   /* of the round, or 0 between two rounds */
    uint32_t number;
    bool has_fixed_parts; /* devices and boot steps do not change */
    uint32_t busy_ticks, busy_at;
    bool has_busy;
    uint32_t revision;
    bh_system_info_view_t next, shown;
} g;

static const char *kind_of(uint32_t class_code) {
    static const struct {
        uint32_t code, mask;
        const char *kind;
    } kinds[] = {
        {0x010000U, 0xFF0000U, "Storage"},        {0x020000U, 0xFF0000U, "Network card"},
        {0x030000U, 0xFF0000U, "Display"},        {0x040000U, 0xFF0000U, "Sound"},
        {0x060000U, 0xFFFF00U, "Host bridge"},    {0x060100U, 0xFFFF00U, "ISA bridge"},
        {0x060000U, 0xFF0000U, "Bridge"},         {0x070000U, 0xFF0000U, "Serial port"},
        {0x090000U, 0xFFFF00U, "Keyboard"},       {0x090200U, 0xFFFF00U, "Mouse"},
        {0x090000U, 0xFF0000U, "Input device"},   {0x0C0300U, 0xFFFF00U, "USB controller"},
        {0x0C0500U, 0xFFFF00U, "System sensors"},
    };
    for (size_t i = 0; i < sizeof(kinds) / sizeof(kinds[0]); ++i) {
        if ((class_code & kinds[i].mask) == kinds[i].code) return kinds[i].kind;
    }
    return "Other device";
}

static void copy_text(char *to, size_t size, const char *from) {
    size_t i = 0;
    for (; i + 1U < size && from[i] != '\0'; ++i) to[i] = from[i];
    to[i] = '\0';
}

static void take_system(const bharat_system_info_v1_QuerySystemResp_t *answer, uint32_t now_ms) {
    g.next.cpus = answer->cpus;
    g.next.memory_total_kib = (uint32_t)(answer->total_memory >> 10);
    g.next.memory_used_kib = (uint32_t)((answer->total_memory - answer->free_memory) >> 10);
    const uint32_t elapsed_ms = now_ms - g.busy_at;
    if (g.has_busy && elapsed_ms != 0U && answer->tick_hz != 0U && answer->cpus != 0U) {
        const uint64_t ticks = (uint64_t)elapsed_ms * answer->tick_hz * answer->cpus / 1000U;
        const uint64_t percent = ticks != 0U ? (uint64_t)(answer->busy_ticks - g.busy_ticks) * 100U / ticks : 0U;
        g.next.load_percent = percent > 100U ? 100U : (uint32_t)percent;
        g.next.load_known = true;
    }
    g.busy_ticks = answer->busy_ticks;
    g.busy_at = now_ms;
    g.has_busy = true;
}

/* False if this operation has nothing more to ask. */
static bool take(const answer_t *answer, uint32_t now_ms) {
    if (answer->system.result != BH_SYSTEM_INFO_RESULT_OK) return false; /* first in all of them */
    if (g.operation == BH_SYSTEM_INFO_V1_OP_QUERY_SYSTEM) {
        take_system(&answer->system, now_ms);
        return false;
    }
    if (g.operation == BH_SYSTEM_INFO_V1_OP_QUERY_PROGRAM) {
        bh_system_program_t *program = &g.next.programs[g.next.program_count++];
        copy_text(program->name, sizeof(program->name), answer->program.name);
        program->memory_kib = (uint32_t)(answer->program.memory >> 10);
        if (answer->program.next <= g.number) return false;
        g.number = answer->program.next;
        return g.next.program_count < BH_SYSTEM_INFO_PROGRAMS;
    }
    ++g.number;
    if (g.operation == BH_SYSTEM_INFO_V1_OP_QUERY_DEVICE) {
        g.next.devices[g.next.device_count++] = (bh_system_found_device_t){
            .vendor = (uint16_t)answer->device.vendor, .device = (uint16_t)answer->device.device,
            .kind = kind_of(answer->device.class_code),
            .is_network = answer->device.class_code >> 16 == 0x02U};
        return g.next.device_count < BH_SYSTEM_INFO_DEVICES;
    }
    bh_system_boot_step_t *event = &g.next.events[g.next.event_count++];
    event->stage = answer->event.stage;
    event->status = answer->event.status;
    copy_text(event->component, sizeof(event->component), answer->event.component);
    copy_text(event->message, sizeof(event->message), answer->event.message);
    return g.next.event_count < BH_SYSTEM_INFO_EVENTS;
}

static bool connect(void) {
    bharat_service_id_t service = 0U;
    bharat_ipc_endpoint_t endpoint = 0U;
    uint32_t version = 0U;
    if (g.service != 0U) return true;
    if (namesvc_lookup(BH_SYSTEM_INFO_NAME, &service, &endpoint, &version) != 0 || endpoint == 0U ||
        service != BHARAT_SERVICE_SYSTEM_INFO_V1 || version < BH_SYSTEM_INFO_VERSION) return false;
    if (g.receive_cap == 0U && ipc_endpoint_create(&g.send_cap, &g.receive_cap) != 0) {
        (void)bharat_ipc_endpoint_close(endpoint);
        return false;
    }
    g.service = (uint32_t)endpoint;
    return true;
}

static void ask(uint32_t now_ms) {
    const bharat_system_info_v1_QuerySystemReq_t request = {.number = g.number};
    const bharat_ipc_msg_header_t header = {
        .header_version = BHARAT_IPC_HEADER_VERSION_V1, .service_id = BHARAT_SERVICE_SYSTEM_INFO_V1,
        .interface_version = BH_SYSTEM_INFO_VERSION, .opcode = g.operation,
        .message_id = g.message + 1U, .payload_size = sizeof(request)};
    if (bharat_ipc_send_cap_ex(g.service, &header, &request, g.send_cap, BH_CAP_RIGHT_ENDPOINT_SEND, 0U) !=
        BHARAT_IPC_STATUS_OK) return; /* somebody else asks just now */
    ++g.message;
    g.asked = true;
    g.asked_at = now_ms;
}

/* True if the answer to the last question is there, or comes in so many ticks */
static bool receive(answer_t *answer, uint64_t ticks) {
    bharat_ipc_msg_header_t header = {0};
    while (bharat_ipc_recv_ex(g.receive_cap, &header, answer, sizeof(*answer), ticks) == BHARAT_IPC_STATUS_OK) {
        if (header.message_id == g.message && header.opcode == g.operation) return true;
    }
    return false;
}

static void start_operation(uint32_t operation) {
    g.operation = operation;
    g.number = 0U;
}

static void start_round(void) {
    g.next = g.shown;
    g.next.program_count = 0U;
    if (!g.has_fixed_parts) g.next.device_count = g.next.event_count = 0U;
    start_operation(BH_SYSTEM_INFO_V1_OP_QUERY_SYSTEM);
}

/* True if this was the last answer of the round */
static bool take_and_go_on(const answer_t *answer, uint32_t now_ms) {
    g.asked = false;
    if (take(answer, now_ms)) return false;
    const uint32_t last = g.has_fixed_parts ? BH_SYSTEM_INFO_V1_OP_QUERY_PROGRAM
                                            : BH_SYSTEM_INFO_V1_OP_QUERY_BOOT_EVENT;
    if (g.operation != last) {
        start_operation(g.operation + 1U);
        return false;
    }
    g.next.known = true;
    g.has_fixed_parts = true;
    g.shown = g.next;
    ++g.revision;
    g.operation = 0U;
    return true;
}

uint32_t bh_system_info_poll(uint32_t now_ms) {
    if (!connect()) return NO_SERVICE_MS;
    if (g.operation == 0U) start_round();
    if (g.asked && now_ms - g.asked_at >= ANSWER_MS) g.asked = false;
    /* Ends: a round has a limited number of questions */
    for (;;) {
        answer_t answer = {0};
        const bool is_new = !g.asked;
        if (is_new) ask(now_ms);
        if (!g.asked || !receive(&answer, is_new ? ANSWER_TICKS : 0U)) return NEXT_MS;
        if (take_and_go_on(&answer, now_ms)) return ROUND_MS;
    }
}

const bh_system_info_view_t *bh_system_info_view(void) { return &g.shown; }
uint32_t bh_system_info_revision(void) { return g.revision; }
