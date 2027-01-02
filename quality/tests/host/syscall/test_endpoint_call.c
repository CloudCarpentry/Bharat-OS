#include <assert.h>
#include <bharat/uapi/ipc/envelope.h>
#include <bharat/uapi/syscall_args.h>
#include <stdio.h>
#include <string.h>

#include "sched/sched.h"
#include "capability/cap_lookup.h"
#include "ipc_endpoint.h"
#include "syscall/usercopy.h"
#include "trap/syscall_context.h"

/* The system call that sends one message and waits for one. The order counts: nothing may be
 * sent if the answer could not be received, and nothing received that the caller does not ask
 * for or cannot learn of. */

#define SEND_CAP 1U
#define RECEIVE_CAP 2U
#define ARRIVED_CAP 77U

static capability_table_t g_table = {.cspace_id = 42U, .owner_core = 2U};
static uint32_t g_sent, g_received, g_closed_send, g_closed_arrived;
static uint64_t g_receive_timeout;
static int g_send_result, g_revoke_result;
static bool g_may_receive, g_may_send, g_range_ok, g_home_answers;
static const void *g_bad_address;

bh_status_t bh_copy_from_user(void *dst, const void *src, size_t size) {
    if (src == g_bad_address) return BH_ERR_FAULT;
    memcpy(dst, src, size);
    return BH_OK;
}
bh_status_t bh_copy_to_user(void *dst, const void *src, size_t size) {
    if (dst == g_bad_address) return BH_ERR_FAULT;
    memcpy(dst, src, size);
    return BH_OK;
}
bh_status_t bh_user_range_validate(const void *ptr, size_t size, bh_user_access_t access) {
    assert(ptr != NULL && size != 0U && access == BH_USER_ACCESS_WRITE);
    return g_range_ok ? BH_OK : BH_ERR_FAULT;
}
kstatus_t cap_use_here(capability_table_t **table, uint32_t *cap) {
    assert(*table == &g_table && *cap != 0U);
    return K_OK;
}
kstatus_t cap_lookup_endpoint(const capability_table_t *table, uint32_t cap,
                              cap_rights_mask_t rights, bh_endpoint_object_t *out) {
    assert(table == &g_table && cap == RECEIVE_CAP && rights == CAP_RIGHT_ENDPOINT_RECEIVE);
    (void)out;
    return g_may_receive ? K_OK : K_ERR_CAP_DENIED;
}
int cap_table_lookup(const capability_table_t *table, uint32_t cap, cap_type_t type,
                     cap_rights_mask_t rights, capability_entry_t *out) {
    assert(table == &g_table && cap == SEND_CAP && type == CAP_TYPE_ENDPOINT &&
           rights == CAP_RIGHT_ENDPOINT_SEND && out == NULL);
    return g_may_send ? 0 : -1;
}
kstatus_t cap_go_home(const capability_table_t *home) {
    assert(home == &g_table);
    return g_home_answers ? K_OK : K_ERR_DEV_OFFLINE;
}
int cap_table_revoke(capability_table_t *table, uint32_t cap) {
    assert(table == &g_table && (cap == SEND_CAP || cap == ARRIVED_CAP));
    if (cap == ARRIVED_CAP) {
        ++g_closed_arrived;
        return 0;
    }
    assert(g_received == 0U); /* given up before the wait */
    ++g_closed_send;
    return g_revoke_result;
}
uint64_t bh_boot_session_id(void) { return 77U; }
int ipc_endpoint_send_ex(capability_table_t *table, uint32_t cap, const void *payload,
                         uint32_t length, uint64_t timeout, uint32_t cap_to_send, uint64_t rights,
                         const ipc_provenance_t *sender) {
    assert(table == &g_table && cap == SEND_CAP && length == 4U && memcmp(payload, "ask", 4) == 0);
    assert(timeout == 5U && cap_to_send == 8U && rights == 0x100000001ULL && g_received == 0U);
    assert(sender->has_provenance && sender->sender_pid == 1234U &&
           sender->sender_process_object_id == 5678U && sender->sender_cspace_id == 42U &&
           sender->sender_owner_core == 2U && sender->reply_cap_to_send == 9U &&
           sender->reply_cap_send_rights == CAP_RIGHT_ENDPOINT_SEND &&
           sender->boot_session_id == 77U && sender->service_incarnation_id == 0U);
    if (g_send_result == IPC_OK) ++g_sent;
    return g_send_result;
}
int ipc_endpoint_receive_envelope(capability_table_t *table, uint32_t cap, void *payload,
                                  uint32_t capacity, uint32_t *length, uint64_t timeout,
                                  bh_ipc_receive_envelope_v1_t *envelope) {
    assert(table == &g_table && cap == RECEIVE_CAP && capacity == 8U);
    g_receive_timeout = timeout;
    ++g_received;
    memcpy(payload, "answer", 7);
    *length = 7U;
    envelope->reply_send_cap = ARRIVED_CAP;
    return IPC_OK;
}

bh_operation_result_t bh_sys_endpoint_call(bh_syscall_ctx_t *ctx);

static char g_request[4] = "ask";
static char g_answer[8];
static uint32_t g_length, g_was_sent;
static bh_ipc_receive_envelope_v1_t g_envelope;

static bharat_sys_endpoint_call_args_t begin(void) {
    g_sent = g_received = g_closed_send = g_closed_arrived = 0U;
    g_send_result = IPC_OK;
    g_revoke_result = 0;
    g_may_receive = g_may_send = g_range_ok = g_home_answers = true;
    g_bad_address = NULL;
    g_was_sent = 7U;
    memset(g_answer, 0, sizeof(g_answer));
    return (bharat_sys_endpoint_call_args_t){
        .version = BH_ENDPOINT_CALL_VERSION_V1,
        .struct_size = sizeof(bharat_sys_endpoint_call_args_t),
        .send_cap = SEND_CAP,
        .payload_ptr = (uintptr_t)g_request,
        .payload_len = sizeof(g_request),
        .cap_to_send = 8U,
        .cap_send_rights = 0x100000001ULL,
        .reply_cap_to_send = 9U,
        .reply_cap_send_rights = CAP_RIGHT_ENDPOINT_SEND,
        .recv_cap = RECEIVE_CAP,
        .send_timeout_ticks = 5U,
        .receive_timeout_ticks = 6U,
        .out_payload_ptr = (uintptr_t)g_answer,
        .out_payload_capacity = sizeof(g_answer),
        .out_envelope_capacity = sizeof(g_envelope),
        .out_len_ptr = (uintptr_t)&g_length,
        .out_envelope_ptr = (uintptr_t)&g_envelope,
        .out_sent_ptr = (uintptr_t)&g_was_sent};
}

static long call(const bharat_sys_endpoint_call_args_t *args) {
    bh_process_t process = {
        .process_id = 1234U, .object_id = 5678U, .security_sandbox_ctx = &g_table};
    bh_syscall_ctx_t ctx = {.process = &process};
    ctx.regs.arg[0] = (uintptr_t)args;
    return bh_sys_endpoint_call(&ctx).value;
}

static void test_request(void) {
    bharat_sys_endpoint_call_args_t args = begin();
    assert(call(&args) == K_OK);
    assert(g_sent == 1U && g_received == 1U && g_closed_send == 0U && g_closed_arrived == 0U);
    assert(g_was_sent == 1U && g_length == 7U && strcmp(g_answer, "answer") == 0);
    assert(g_envelope.reply_send_cap == ARRIVED_CAP && g_receive_timeout == 6U);

    /* Not sent, so there is nothing to wait for */
    args = begin();
    g_send_result = IPC_ERR_TIMEOUT;
    assert(call(&args) == K_ERR_TIMEOUT && g_received == 0U && g_was_sent == 0U);
    args.out_sent_ptr = 0U;
    assert(call(&args) == K_ERR_TIMEOUT);
    g_send_result = IPC_OK;
    assert(call(&args) == K_OK && g_closed_send == 0U);
}

static void test_refused(void) {
#define REFUSED(change, status)                                                             \
    do {                                                                                    \
        bharat_sys_endpoint_call_args_t args = begin();                                     \
        args.flags = BH_ENDPOINT_CALL_F_ANSWER;                                             \
        change;                                                                             \
        assert(call(&args) == (status) && g_sent + g_received + g_closed_send == 0U);       \
    } while (0)
    REFUSED(args.version = 2U, K_ERR_INVALID_ARG);
    REFUSED(args.struct_size -= 8U, K_ERR_INVALID_ARG);
    REFUSED(args.flags |= 2U, K_ERR_INVALID_ARG);
    REFUSED(args.payload_len = 0U, K_ERR_INVALID_ARG);
    REFUSED(args.payload_len = BHARAT_IPC_ENDPOINT_PAYLOAD_MAX + 1U, K_ERR_INVALID_ARG);
    REFUSED(args.out_payload_ptr = 0U, K_ERR_INVALID_ARG);
    REFUSED(args.out_payload_capacity = 0U, K_ERR_INVALID_ARG);
    REFUSED(args.out_len_ptr = 0U, K_ERR_INVALID_ARG);
    REFUSED(args.out_envelope_ptr = 0U, K_ERR_INVALID_ARG);
    REFUSED(args.out_envelope_capacity -= 1U, K_ERR_INVALID_ARG);
    REFUSED(g_may_receive = false, K_ERR_CAP_DENIED);
    REFUSED(g_range_ok = false, K_ERR_FAULT);
    REFUSED(g_bad_address = g_request, K_ERR_FAULT);
}

static void test_answer(void) {
    bharat_sys_endpoint_call_args_t args = begin();
    args.flags = BH_ENDPOINT_CALL_F_ANSWER;
    assert(call(&args) == K_OK && g_sent == 1U && g_received == 1U && g_closed_send == 1U);

    /* A client that does not take its answer does not stop the service */
    begin();
    g_send_result = IPC_ERR_WOULD_BLOCK;
    assert(call(&args) == K_OK && g_received == 1U && g_closed_send == 1U && g_was_sent == 0U);
    begin();
    g_send_result = IPC_ERR_PERM;
    g_may_send = false; /* gone, or never a right to answer, which is not touched */
    assert(call(&args) == K_OK && g_received == 1U && g_closed_send == 0U && g_was_sent == 0U);
    begin();
    g_revoke_result = CAP_REVOKE_NO_ENTRY; /* the client ended it after it got the answer */
    assert(call(&args) == K_OK && g_received == 1U);

    /* What still takes a slot is reported */
    begin();
    g_revoke_result = K_ERR_TIMEOUT;
    assert(call(&args) == K_ERR_BAD_STATE && g_received == 0U && g_was_sent == 1U);
    begin();
    g_home_answers = false;
    assert(call(&args) == K_ERR_BAD_STATE && g_received == 0U && g_closed_send == 0U);
}

/* The caller cannot learn what arrived, so it must not have to close it. */
static void test_bad_output(void) {
    const void *const outputs[] = {g_answer, &g_length, &g_envelope};
    for (size_t i = 0; i < sizeof(outputs) / sizeof(outputs[0]); ++i) {
        const bharat_sys_endpoint_call_args_t args = begin();
        g_bad_address = outputs[i];
        assert(call(&args) == K_ERR_FAULT && g_closed_arrived == 1U);
    }
    const bharat_sys_endpoint_call_args_t args = begin();
    g_bad_address = &g_was_sent;
    assert(call(&args) == K_ERR_FAULT && g_received == 0U);
}

int main(void) {
    test_request();
    test_refused();
    test_answer();
    test_bad_output();
    printf("test_endpoint_call passed\n");
    return 0;
}
