/* SPDX-License-Identifier: MIT */
/* The client library and the answers of the process manager, with a kernel and an IPC of this test. */
#undef NDEBUG
#include "system_info.h"

#include <assert.h>
#include <string.h>
#include <bharat/namesvc/client.h>
#include <bharat/system_info/client.h>
#include <bharat/uapi/capability/rights.h>
#include <ipc_user.h>

enum { SERVICE = 7, SEND = 8, RECEIVE = 9 };

/* ---- the kernel ---- */

static uint32_t busy[2];
static uint32_t programs = 3;
static uint64_t free_memory = 96U << 20;

bool bh_pm_query_kernel(uint32_t operation, uint32_t number, void *out) {
    static const bh_system_device_t devices[] = {
        {.vendor = 0x1AF4, .device = 0x1000, .class_code = 2},
        {.vendor = 0x1234, .device = 0x1111, .class_code = 3},
        {.vendor = 0x8086, .device = 0x2934, .class_code = 0x0C, .subclass = 3},
        {.vendor = 1, .device = 2, .class_code = 0xFF},
    };
    if (operation == BH_BOOTSTRAP_OP_QUERY_SYSTEM && number < 2U) {
        *(bh_system_info_t *)out = (bh_system_info_t){.total_memory = 128U << 20, .free_memory = free_memory,
                                                      .cpus = 2, .tick_hz = 100, .busy_ticks = busy[number]};
        return true;
    }
    if (operation == BH_BOOTSTRAP_OP_QUERY_DEVICE && number < sizeof(devices) / sizeof(devices[0])) {
        *(bh_system_device_t *)out = devices[number];
        return true;
    }
    if (operation == BH_BOOTSTRAP_OP_QUERY_BOOT_EVENT && number < 1U) {
        bh_boot_event_record_t *event = out;
        *event = (bh_boot_event_record_t){.stage = BH_BOOT_STAGE_MEMORY, .status = BH_BOOT_STATUS_OK};
        memset(event->component, 'c', sizeof(event->component) - 1U);
        memset(event->message, 'm', sizeof(event->message) - 1U);
        return true;
    }
    return false;
}

bool bh_pm_query_memory(uint32_t process_cap, uint64_t *used) {
    *used = (process_cap + 1U) * 4096U;
    return true;
}

static bool is_locked;
static uint32_t locks;
void bh_pm_table_lock(void) {
    assert(!is_locked);
    is_locked = true;
    ++locks;
}
void bh_pm_table_unlock(void) {
    assert(is_locked);
    is_locked = false;
}

/* Every second place of the table is empty */
bool bh_pm_running_program(uint32_t place, const char **name, uint32_t *process_cap) {
    assert(is_locked);
    if (place % 2U == 0U || place / 2U >= programs) return false;
    *name = "program";
    *process_cap = place;
    return true;
}

/* ---- the IPC ---- */

static bool has_service, is_full, loses_answers, is_slow;
static bool has_answer;
static bharat_ipc_msg_header_t answer_header;
static bh_system_info_response_t answer;
static uint32_t questions;

int namesvc_lookup(const char *name, bharat_service_id_t *service, bharat_ipc_endpoint_t *endpoint,
                   uint32_t *version) {
    assert(strcmp(name, BH_SYSTEM_INFO_NAME) == 0);
    *service = BHARAT_SERVICE_SYSTEM_INFO_V1;
    *endpoint = has_service ? SERVICE : 0U;
    *version = BH_SYSTEM_INFO_VERSION;
    return has_service ? 0 : NAMESVC_STATUS_ERR_NOTFOUND;
}

/* The only system call here creates the endpoint for the answers */
long bh_syscall(long number, long arguments, long a2, long a3, long a4, long a5, long a6) {
    const bharat_sys_endpoint_create_args_t *args = (const void *)(uintptr_t)arguments;
    (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    assert(number == SYSCALL_ENDPOINT_CREATE);
    *(uint32_t *)(uintptr_t)args->out_send_cap_ptr = SEND;
    *(uint32_t *)(uintptr_t)args->out_recv_cap_ptr = RECEIVE;
    return 0;
}

int32_t bharat_ipc_endpoint_close(bharat_ipc_endpoint_t endpoint) {
    (void)endpoint;
    return 0;
}

int32_t bharat_ipc_send_cap_ex(bharat_ipc_endpoint_t endpoint, const bharat_ipc_msg_header_t *header,
                               const void *payload, bharat_cap_handle_t cap, uint64_t rights, uint64_t timeout) {
    assert(endpoint == SERVICE && cap == SEND && rights == BH_CAP_RIGHT_ENDPOINT_SEND && timeout == 0U);
    if (is_full) return BHARAT_IPC_STATUS_ERR_BUSY;
    ++questions;
    const uint32_t size = bh_pm_system_info_answer(header, payload, &answer);
    assert(size != 0U);
    has_answer = !loses_answers;
    answer_header = *header;
    answer_header.payload_size = size;
    return BHARAT_IPC_STATUS_OK;
}

int32_t bharat_ipc_recv_ex(bharat_ipc_endpoint_t endpoint, bharat_ipc_msg_header_t *header, void *payload,
                           uint32_t size, uint64_t timeout) {
    assert(endpoint == RECEIVE && timeout <= 1U && size >= answer_header.payload_size);
    if (!has_answer || (is_slow && timeout != 0U)) return BHARAT_IPC_STATUS_ERR_BUSY;
    has_answer = false;
    *header = answer_header;
    memcpy(payload, &answer, answer_header.payload_size);
    return BHARAT_IPC_STATUS_OK;
}

/* ---- the tests ---- */

static uint32_t request(uint32_t opcode, uint32_t number, uint32_t reserved, bh_system_info_response_t *out) {
    const bharat_system_info_v1_QuerySystemReq_t body = {.number = number, .reserved = reserved};
    const bharat_ipc_msg_header_t header = {.service_id = BHARAT_SERVICE_SYSTEM_INFO_V1, .opcode = opcode,
                                            .interface_version = BH_SYSTEM_INFO_VERSION,
                                            .payload_size = sizeof(body)};
    return bh_pm_system_info_answer(&header, &body, out);
}

static void test_answers(void) {
    bh_system_info_response_t out;
    busy[0] = 5;
    busy[1] = 6;
    assert(request(BH_SYSTEM_INFO_V1_OP_QUERY_SYSTEM, 0, 0, &out) == sizeof(out.system));
    assert(out.system.result == BH_SYSTEM_INFO_RESULT_OK && out.system.cpus == 2U && out.system.busy_ticks == 11U);
    (void)request(BH_SYSTEM_INFO_V1_OP_QUERY_SYSTEM, 1, 0, &out);
    assert(out.system.result == BH_SYSTEM_INFO_RESULT_INVALID_ARGUMENT);
    (void)request(BH_SYSTEM_INFO_V1_OP_QUERY_SYSTEM, 0, 1, &out);
    assert(out.system.result == BH_SYSTEM_INFO_RESULT_INVALID_ARGUMENT && out.system.cpus == 0U);

    (void)request(BH_SYSTEM_INFO_V1_OP_QUERY_PROGRAM, 0, 0, &out);
    assert(strcmp(out.program.name, "process_manager") == 0 && out.program.next == 1U);
    /* The empty places are left out */
    (void)request(BH_SYSTEM_INFO_V1_OP_QUERY_PROGRAM, 1, 0, &out);
    assert(strcmp(out.program.name, "program") == 0 && out.program.next == 3U && out.program.memory == 8192U);
    (void)request(BH_SYSTEM_INFO_V1_OP_QUERY_PROGRAM, UINT32_MAX, 0, &out);
    assert(out.program.result == BH_SYSTEM_INFO_RESULT_NOT_FOUND);

    (void)request(BH_SYSTEM_INFO_V1_OP_QUERY_DEVICE, 2, 0, &out);
    assert(out.device.class_code == 0x0C0300U);
    (void)request(BH_SYSTEM_INFO_V1_OP_QUERY_DEVICE, 4, 0, &out);
    assert(out.device.result == BH_SYSTEM_INFO_RESULT_NOT_FOUND);
    /* A long text is cut, and still ends */
    (void)request(BH_SYSTEM_INFO_V1_OP_QUERY_BOOT_EVENT, 0, 0, &out);
    assert(strlen(out.event.message) == sizeof(out.event.message) - 1U);

    assert(request(0, 0, 0, &out) == 0U && request(5, 0, 0, &out) == 0U);
    const bharat_system_info_v1_QuerySystemReq_t body = {0};
    bharat_ipc_msg_header_t header = {.service_id = BHARAT_SERVICE_SYSTEM_INFO_V1, .opcode = 1,
                                      .interface_version = BH_SYSTEM_INFO_VERSION, .payload_size = 4};
    assert(bh_pm_system_info_answer(&header, &body, &out) == 0U);
    header.payload_size = sizeof(body);
    header.interface_version = 2;
    assert(bh_pm_system_info_answer(&header, &body, &out) == 0U);
}

/* Polls until there is a new answer, and returns the time then */
static uint32_t run_round(uint32_t now) {
    const uint32_t before = bh_system_info_revision();
    for (int i = 0; i < 200 && bh_system_info_revision() == before; ++i) now += bh_system_info_poll(now);
    assert(bh_system_info_revision() == before + 1U);
    return now;
}

static void test_client(void) {
    const bh_system_info_view_t *view = bh_system_info_view();
    uint32_t now = UINT32_MAX - 3000U; /* the clock starts again at 0 during the test */

    assert(!view->known && bh_system_info_poll(now) >= 1000U && questions == 0U);
    has_service = true;
    busy[0] = UINT32_MAX - 5U; /* and so does the counter of the kernel */
    now = run_round(now);
    assert(view->known && !view->load_known && view->cpus == 2U);
    assert(view->memory_total_kib == 128U << 10 && view->memory_used_kib == 32U << 10);
    assert(view->program_count == 4U && view->programs[1].memory_kib == 8U);
    assert(view->device_count == 4U && view->devices[0].is_network && !view->devices[1].is_network);
    assert(strcmp(view->devices[0].kind, "Network card") == 0);
    assert(strcmp(view->devices[2].kind, "USB controller") == 0 && strcmp(view->devices[3].kind, "Other device") == 0);
    assert(view->event_count == 1U && view->events[0].stage == BH_BOOT_STAGE_MEMORY);

    /* About a second later one of two CPUs has worked for about half a second */
    const uint32_t first = questions;
    busy[0] += 50U;
    free_memory -= 1U << 20;
    programs = 1;
    now = run_round(now);
    assert(view->load_known && view->load_percent >= 20U && view->load_percent <= 25U);
    assert(view->memory_used_kib == 33U << 10 && view->program_count == 2U && view->device_count == 4U);
    assert(questions - first < first); /* the devices and the boot are not asked again */

    busy[0] += 100000U;
    now = run_round(now);
    assert(view->load_percent == 100U);

    /* One call is enough if the answers come at once. Otherwise they are looked for later. */
    const uint32_t revision = bh_system_info_revision();
    assert(bh_system_info_poll(now) >= 1000U && bh_system_info_revision() == revision + 1U);
    is_slow = true;
    assert(bh_system_info_poll(now) < 100U && bh_system_info_revision() == revision + 1U);
    now = run_round(now);
    is_slow = false;

    /* The kept answer stays while there is no room, or no answer */
    is_full = true;
    for (int i = 0; i < 100; ++i) now += bh_system_info_poll(now);
    assert(view->known && view->program_count == 2U);
    is_full = false;
    loses_answers = true;
    for (int i = 0; i < 100; ++i) now += bh_system_info_poll(now);
    loses_answers = false;
    now = run_round(now);

    /* More programs than there are places */
    programs = 60;
    (void)run_round(now);
    assert(view->program_count == BH_SYSTEM_INFO_PROGRAMS);
}

int main(void) {
    test_answers();
    assert(locks != 0U && !is_locked);
    busy[0] = busy[1] = 0;
    test_client();
    return 0;
}
