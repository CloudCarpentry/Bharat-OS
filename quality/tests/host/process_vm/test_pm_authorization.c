/* Who may do what with a process, through the real loop of the process manager. Nothing here
 * installs a test backend for capabilities, so the service decides as it does in a product. */
#include <assert.h>
#include <setjmp.h>
#include <stdio.h>
#include <string.h>

#include "../../../../core/services/process_manager/process_manager.h"
#include <bharat/uapi/ipc/status.h>
#include <bharat/uapi/process_manager/contract_v1.h>

#define OWNER 11U /* process objects */
#define OTHER 12U
#define EXECUTABLE 1122U
#define REPORT_CAP 70U
#define REPLY_CAP 71U

static jmp_buf g_no_more_messages;
static bool g_pending;
static bharat_ipc_msg_header_t g_header;
static uint8_t g_request[128];
static bh_ipc_receive_envelope_v1_t g_envelope;
static bharat_ipc_msg_header_t g_answer_header;
static uint8_t g_answer[256];
static bool g_answered;
static uint32_t g_closed_reports, g_terminated, g_reaped, g_created;
static bool g_program_ended;

int32_t bharat_ipc_recv_envelope_ex(bharat_ipc_endpoint_t endpoint, bharat_ipc_msg_header_t *header,
                                    void *payload, uint32_t size, uint64_t timeout,
                                    bh_ipc_receive_envelope_v1_t *envelope) {
    (void)endpoint; (void)timeout;
    if (!g_pending) longjmp(g_no_more_messages, 1);
    g_pending = false;
    assert(size >= sizeof(g_request));
    *header = g_header;
    memcpy(payload, g_request, sizeof(g_request));
    *envelope = g_envelope;
    return BHARAT_IPC_STATUS_OK;
}

int32_t bharat_ipc_send(bharat_ipc_endpoint_t endpoint, const bharat_ipc_msg_header_t *header,
                        const void *payload) {
    assert(endpoint == REPLY_CAP && header->payload_size <= sizeof(g_answer));
    g_answer_header = *header;
    if (payload) memcpy(g_answer, payload, header->payload_size);
    g_answered = true;
    return BHARAT_IPC_STATUS_OK;
}

int32_t bharat_ipc_endpoint_close(bharat_ipc_endpoint_t endpoint) {
    if (endpoint == REPORT_CAP) ++g_closed_reports;
    return 0;
}
int bharat_sched_yield(void) { return 0; }

static bharat_status_t create(void *ctx, const bh_pm_kernel_create_req_t *req, bh_pm_kernel_process_t *out) {
    (void)ctx; (void)req;
    out->pid = 2000U + ++g_created;
    return 0;
}
static bharat_status_t space(void *ctx, bh_pm_kernel_process_t *proc, uint32_t profile, bh_vm_kernel_space_t *out) {
    (void)ctx; (void)profile;
    out->space_id = proc->pid;
    return 0;
}
static bharat_status_t image(void *ctx, bh_pm_kernel_process_t *proc, bh_vm_kernel_space_t *vm,
                             const bh_user_image_plan_v1_t *plan, bh_pm_kernel_image_result_t *out) {
    (void)ctx; (void)vm;
    out->main_thread_id = proc->pid;
    out->entry_point = plan->entry_point;
    return 0;
}
static bharat_status_t start(void *ctx, bh_pm_kernel_process_t *proc) { (void)ctx; (void)proc; return 0; }
static bharat_status_t terminate(void *ctx, bh_pm_kernel_process_t *proc) {
    (void)ctx; (void)proc;
    ++g_terminated;
    return 0;
}
static bharat_status_t reap(void *ctx, bh_pm_kernel_process_t *proc) { (void)ctx; (void)proc; ++g_reaped; return 0; }
static bharat_status_t query_exit(void *ctx, bh_pm_kernel_process_t *proc, int32_t *code, uint32_t *reason) {
    (void)ctx; (void)proc;
    *code = 0;
    *reason = 1U;
    return g_program_ended ? BHARAT_IPC_STATUS_OK : BHARAT_IPC_STATUS_ERR_BUSY;
}

/* Sends one message as this process. Returns whether there was an answer. */
static bool ask(uint64_t sender, uint32_t version, uint32_t opcode, const void *request, uint32_t size,
                uint32_t cap) {
    g_header = (bharat_ipc_msg_header_t){.header_version = BHARAT_IPC_HEADER_VERSION_V1,
        .service_id = PROCESS_MANAGER_SERVICE_ID, .interface_version = version, .opcode = opcode,
        .payload_size = size};
    memset(g_request, 0, sizeof(g_request));
    memcpy(g_request, request, size);
    g_envelope = (bh_ipc_receive_envelope_v1_t){.sender_process_object_id = sender,
        .valid_fields = sender != 0U ? BH_IPC_ENVELOPE_F_SENDER_PROCESS_OBJECT : 0U,
        .authority_cap = cap, .reply_send_cap = REPLY_CAP};
    memset(g_answer, 0, sizeof(g_answer));
    g_answered = false;
    g_pending = true;
    if (setjmp(g_no_more_messages) == 0) process_manager_loop(1U);
    return g_answered;
}

static uint32_t ask_about(uint64_t sender, uint32_t opcode, bh_pm_handle_t handle) {
    union {
        bh_pm_query_request_v1_t any;
        bh_pm_wait_request_v1_t wait;
    } request = {0};
    request.any = (bh_pm_query_request_v1_t){.abi_version = BH_PM_INTERFACE_VERSION_V1,
        .struct_size = sizeof(request.any), .process_handle = handle};
    uint32_t size = sizeof(request.any);
    if (opcode == BH_PM_OP_WAIT_V1) {
        request.wait.struct_size = size = sizeof(request.wait);
        request.wait.wait_flags = BH_PM_WAIT_NONBLOCK;
    }
    assert(ask(sender, BH_PM_INTERFACE_VERSION_V1, opcode, &request, size, 0U));
    return (uint32_t)g_answer_header.status;
}

static bh_pm_handle_t spawn(uint64_t sender) {
    bh_pm_spawn_request_v1_t request = {.abi_version = BH_PM_INTERFACE_VERSION_V1,
        .struct_size = sizeof(request), .executable_handle = EXECUTABLE, .reserved = 5U,
        .process_name = "program"};
    assert(ask(sender, BH_PM_INTERFACE_VERSION_V1, BH_PM_OP_SPAWN_V1, &request, sizeof(request), REPORT_CAP));
    bh_pm_spawn_response_v1_t answer;
    memcpy(&answer, g_answer, sizeof(answer));
    assert(answer.status == 0 && answer.process_handle != 0U);
    assert(answer.incarnation_id == answer.kernel_process_id); /* what the kernel reports as well */
    return answer.process_handle;
}

static void test_only_the_owner_uses_a_process(void) {
    static const uint32_t operations[] = {BH_PM_OP_QUERY_V1, BH_PM_OP_REQUEST_TERMINATE_V1,
                                          BH_PM_OP_WAIT_V1, BH_PM_OP_REAP_V1};
    const bh_pm_handle_t handle = spawn(OWNER);
    for (uint32_t i = 0; i < 4U; ++i) {
        /* Another process cannot tell this from a handle that never existed */
        assert((int32_t)ask_about(OTHER, operations[i], handle) == BHARAT_IPC_STATUS_ERR_NOT_FOUND);
        assert((int32_t)ask_about(OTHER, operations[i], 0U) == BHARAT_IPC_STATUS_ERR_NOT_FOUND);
    }
    assert(g_terminated == 0U && g_reaped == 0U);
    assert(ask_about(OWNER, BH_PM_OP_QUERY_V1, handle) == BHARAT_IPC_STATUS_OK);
    assert(ask_about(OWNER, BH_PM_OP_REQUEST_TERMINATE_V1, handle) == BHARAT_IPC_STATUS_OK);
    assert(g_terminated == 1U && g_closed_reports == 0U);

    /* The capability that came with the request is given back when the program is gone, once */
    g_program_ended = true;
    assert(!bh_pm_collect_ended() && g_closed_reports == 1U);
    assert((int32_t)ask_about(OTHER, BH_PM_OP_REAP_V1, handle) == BHARAT_IPC_STATUS_ERR_NOT_FOUND);
    assert(ask_about(OWNER, BH_PM_OP_REAP_V1, handle) == BHARAT_IPC_STATUS_OK);
    assert((int32_t)ask_about(OWNER, BH_PM_OP_QUERY_V1, handle) == BHARAT_IPC_STATUS_ERR_NOT_FOUND);
    assert(g_closed_reports == 1U && g_reaped == 1U && bh_pm_get_active_count() == 0);
    g_program_ended = false;
}

static void test_sender_must_be_known(void) {
    const uint32_t created = g_created;
    const bh_pm_spawn_request_v1_t request = {.abi_version = BH_PM_INTERFACE_VERSION_V1,
        .struct_size = sizeof(request), .executable_handle = EXECUTABLE, .process_name = "program"};
    g_closed_reports = 0U;
    assert(!ask(0U, BH_PM_INTERFACE_VERSION_V1, BH_PM_OP_SPAWN_V1, &request, sizeof(request), REPORT_CAP));
    assert(g_created == created && g_closed_reports == 1U);
}

static void test_legacy_interface_is_refused(void) {
    const pm_req_create_t make = {.executable_id = 1U, .priority = 1U};
    const pm_req_start_t named = {.process_id = 1U};
    static const uint32_t caps[] = {0U, REPORT_CAP};
    for (uint32_t i = 0; i < 2U; ++i) {
        assert(ask(OWNER, 0U, PM_OP_CREATE, &make, sizeof(make), caps[i]) &&
               g_answer_header.status == BHARAT_IPC_STATUS_ERR_PERM);
        for (uint32_t opcode = PM_OP_START; opcode <= PM_OP_QUERY; ++opcode) {
            assert(ask(OWNER, 0U, opcode, &named, sizeof(named), caps[i]) &&
                   g_answer_header.status == BHARAT_IPC_STATUS_ERR_PERM);
        }
    }
}

int main(void) {
    static uint8_t elf[1024];
    static const uint8_t ident[] = {0x7f, 'E', 'L', 'F', 2, 1, 1};
    memcpy(elf, ident, sizeof(ident));
    elf[16] = 2U; elf[18] = 62U; elf[20] = 1U; elf[25] = 0x10U; elf[32] = 64U; elf[54] = 56U; elf[56] = 1U;
    elf[64] = 1U; elf[68] = 5U; elf[72] = 120U; elf[81] = 0x10U; elf[96] = 100U; elf[104] = 100U;

    const bh_pm_kernel_ops_t ops = {.create_process = create, .create_vm_space = space,
        .realize_image = image, .start_process = start, .request_terminate = terminate,
        .reap_process = reap, .query_exit = query_exit};
    process_manager_init();
    assert(bh_pm_set_kernel_ops(&ops) == BHARAT_IPC_STATUS_OK);
    assert(bh_pm_register_executable(EXECUTABLE, elf, sizeof(elf)) == BHARAT_STATUS_OK);
    test_only_the_owner_uses_a_process();
    test_sender_must_be_known();
    test_legacy_interface_is_refused();
    puts("process manager authorization tests passed");
    return 0;
}
