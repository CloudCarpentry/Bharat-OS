#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <string.h>
#include <assert.h>
#include <time.h>
#include "binder_protocol_host_support.h"
#include "compat/android/android_binder_fd.h"

/* Mock for bh_translation_event_record in host test environments */
void bh_translation_event_record(int event) {
    (void)event;
}

typedef struct {
    android_binder_handle_t h;
    bp_ctx_t client;
    bp_ctx_t server;
    bp_user_t cu;
    bp_user_t su;
} fixture_t;

static void reset_all(void) {
    android_binder_dist_reset();
    android_binder_protocol_reset();
}

static android_binder_handle_t register_service(uint32_t service_id,
                                                uint32_t core,
                                                uint32_t pid,
                                                android_sec_sid_t sid) {
    android_binder_handle_t h;
    memset(&h, 0, sizeof(h));
    assert(android_binder_node_register(service_id, core, pid, sid, &h) == 0);
    return h;
}

static void setup_fixture(fixture_t* f, uint32_t service_id) {
    reset_all();
    memset(f, 0, sizeof(*f));
    bp_user_init(&f->cu, 0x100000000ULL);
    bp_user_init(&f->su, 0x200000000ULL);
    f->h = register_service(service_id, 0, 50, ANDROID_SEC_SID_SYSTEM_SERVER);
    assert(bp_ctx_init(&f->server, &f->su, ANDROID_BINDER_ABI_X86_64,
                       ANDROID_BINDER_DOMAIN_BINDER, 50, 1000,
                       ANDROID_SEC_SID_SYSTEM_SERVER, 0) == 0);
    assert(android_binder_protocol_set_service(&f->server.proto, &f->h) == 0);
    assert(bp_ctx_init(&f->client, &f->cu, ANDROID_BINDER_ABI_X86_64,
                       ANDROID_BINDER_DOMAIN_BINDER, 101, 1101,
                       ANDROID_SEC_SID_APP, 0) == 0);
    assert(android_binder_protocol_bind_handle(&f->client.proto, 1, &f->h) == 0);
}

static int send_and_drain(bp_ctx_t* c, uint32_t handle, uint32_t code,
                          const void* payload, uint32_t payload_size) {
    bp_bwr_t bwr;
    int rc = bp_ctx_send(c, handle, code, 0U, payload, payload_size, 512, &bwr);
    if (rc != 0) {
        return rc;
    }
    bp_event_t ev[BP_MAX_EVENTS];
    int n = bp_parse_events(c, (uint32_t)bwr.read_consumed, ev, BP_MAX_EVENTS);
    if (n > 0) for (int _fi = 0; _fi < n; _fi++) if (ev[_fi].data_buffer) bp_free_buffer(c, ev[_fi].data_buffer);
    assert(n >= 1);
    assert(ev[0].cmd == ANDROID_BINDER_BR_TRANSACTION_COMPLETE);
    return 0;
}

static void test_context_init_and_repeated_destruction(void) {
    printf("  [1] Context initialization and repeated destruction...\n");
    reset_all();

    bp_user_t u;
    bp_user_init(&u, 0x100000000ULL);
    bp_ctx_t c;
    assert(bp_ctx_init(&c, &u, ANDROID_BINDER_ABI_X86_64,
                       ANDROID_BINDER_DOMAIN_BINDER, 10, 1000,
                       ANDROID_SEC_SID_APP, 0) == 0);
    uint32_t id = android_binder_protocol_context_id(&c.proto);
    assert(id != 0U);
    assert(android_binder_protocol_is_active(&c.proto) == 1);
    assert(android_binder_protocol_context_lookup(id) == &c.proto);
    assert(android_binder_protocol_active_context_count() == 1U);

    /* Duplicate init on an active context is rejected. */
    android_binder_protocol_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.abi = ANDROID_BINDER_ABI_X86_64;
    cfg.domain = ANDROID_BINDER_DOMAIN_BINDER;
    cfg.caller_sid = ANDROID_SEC_SID_APP;
    cfg.caller_pid = 10;
    cfg.caller_euid = 1000;
    cfg.copy = c.proto.copy;
    assert(android_binder_protocol_init(&c.proto, &cfg) ==
           ANDROID_BINDER_PROTO_ERR_BUSY);

    /* Repeated close and destroy are idempotent. */
    assert(android_binder_protocol_close(&c.proto) == 0);
    assert(android_binder_protocol_close(&c.proto) == 0);
    assert(android_binder_protocol_destroy(&c.proto) == 0);
    assert(android_binder_protocol_is_active(&c.proto) == 0);
    assert(android_binder_protocol_context_lookup(id) == NULL);
    assert(android_binder_protocol_active_context_count() == 0U);
    assert(android_binder_protocol_ioctl(&c.proto, ANDROID_BINDER_CMD_VERSION,
                                         0) ==
           ANDROID_BINDER_PROTO_ERR_STALE_CONTEXT);

    android_binder_protocol_diagnostics_t diag;
    android_binder_get_protocol_diagnostics(&c.proto, &diag);
    assert(diag.context_closes == 1U);
}

static void test_stale_context_identity_after_reuse(void) {
    printf("  [2] Stale context identities after storage reuse...\n");
    reset_all();

    bp_user_t u;
    bp_user_init(&u, 0x100000000ULL);
    bp_ctx_t c;
    assert(bp_ctx_init(&c, &u, ANDROID_BINDER_ABI_X86_64,
                       ANDROID_BINDER_DOMAIN_BINDER, 11, 2001,
                       ANDROID_SEC_SID_APP, 0) == 0);
    uint32_t old_id = android_binder_protocol_context_id(&c.proto);
    assert(android_binder_protocol_close(&c.proto) == 0);

    assert(bp_ctx_init(&c, &u, ANDROID_BINDER_ABI_X86_64,
                       ANDROID_BINDER_DOMAIN_BINDER, 12, 1002,
                       ANDROID_SEC_SID_APP, 0) == 0);
    uint32_t new_id = android_binder_protocol_context_id(&c.proto);
    assert(new_id != 0U && new_id != old_id);
    assert(android_binder_protocol_context_lookup(old_id) == NULL);
    assert(android_binder_protocol_context_lookup(new_id) == &c.proto);
    assert(android_binder_protocol_active_context_count() == 1U);

    /* A pending call from the old context generation cannot receive a reply
     * after the same storage is reused by a new context. */
    reset_all();
    fixture_t f;
    setup_fixture(&f, 610);
    uint8_t one = 0x11U;
    uint8_t reply = 0x22U;
    assert(send_and_drain(&f.client, 1, 0x10U, &one, 1U) == 0);
    bp_bwr_t bwr;
    assert(bp_ctx_read(&f.server, 512, &bwr) == 0);
    bp_event_t ev[BP_MAX_EVENTS];
    assert(bp_parse_events(&f.server, (uint32_t)bwr.read_consumed, ev,
                           BP_MAX_EVENTS) == 1);
    for (int _fi = 0; _fi < 1; _fi++) if (ev[_fi].data_buffer) bp_free_buffer(&f.server, ev[_fi].data_buffer);
    assert(ev[0].cmd == ANDROID_BINDER_BR_TRANSACTION_64);
    uint32_t old_client_id = android_binder_protocol_context_id(&f.client.proto);
    assert(android_binder_protocol_close(&f.client.proto) == 0);

    /* Reuse the client storage as a new client context. */
    assert(bp_ctx_init(&f.client, &f.cu, ANDROID_BINDER_ABI_X86_64,
                       ANDROID_BINDER_DOMAIN_BINDER, 111, 1211,
                       ANDROID_SEC_SID_APP, 0) == 0);
    assert(android_binder_protocol_context_lookup(old_client_id) == NULL);
    assert(android_binder_protocol_bind_handle(&f.client.proto, 1, &f.h) == 0);

    /* The old server frame was cancelled at client close. */
    assert(bp_ctx_reply(&f.server, 0x99U, &reply, 1U, 512, &bwr) ==
           ANDROID_BINDER_PROTO_ERR_NO_PENDING_CALL);
    assert(bp_ctx_read(&f.client, 512, &bwr) == 0);
    assert(bwr.read_consumed == 0U);
    assert(android_binder_protocol_close(&f.client.proto) == 0);
    assert(android_binder_protocol_close(&f.server.proto) == 0);
}

static void test_client_termination_with_pending_calls(void) {
    printf("  [3] Client termination with pending calls...\n");

    /* Exit before server receives the transaction. */
    fixture_t f;
    setup_fixture(&f, 620);
    uint8_t payload[4] = { 1, 2, 3, 4 };
    assert(send_and_drain(&f.client, 1, 0x20U, payload, sizeof(payload)) == 0);
    assert(android_binder_protocol_process_exit(&f.client.proto) == 0);
    android_binder_diagnostics_t core_diag;
    android_binder_get_diagnostics(&core_diag);
    assert(core_diag.queue_depth_tx == 0U);
    assert(core_diag.transactions_cancelled_on_context_exit >= 1U);

    bp_bwr_t bwr;
    assert(bp_ctx_read(&f.server, 512, &bwr) == 0);
    assert(bwr.read_consumed == 0U);
    assert(bp_ctx_reply(&f.server, 0x21U, payload, 4U, 0, &bwr) ==
           ANDROID_BINDER_PROTO_ERR_NO_PENDING_CALL);

    android_binder_protocol_diagnostics_t diag;
    android_binder_get_protocol_diagnostics(&f.client.proto, &diag);
    assert(diag.process_exits >= 1U);

    /* Exit while the server is processing the transaction. */
    setup_fixture(&f, 621);
    assert(send_and_drain(&f.client, 1, 0x22U, payload, sizeof(payload)) == 0);
    assert(bp_ctx_read(&f.server, 512, &bwr) == 0);
    bp_event_t ev[BP_MAX_EVENTS];
    assert(bp_parse_events(&f.server, (uint32_t)bwr.read_consumed, ev,
                           BP_MAX_EVENTS) == 1);
    for (int _fi = 0; _fi < 1; _fi++) if (ev[_fi].data_buffer) bp_free_buffer(&f.server, ev[_fi].data_buffer);
    assert(ev[0].cmd == ANDROID_BINDER_BR_TRANSACTION_64);
    assert(android_binder_protocol_process_exit(&f.client.proto) == 0);
    assert(bp_ctx_reply(&f.server, 0x23U, payload, 4U, 512, &bwr) ==
           ANDROID_BINDER_PROTO_ERR_NO_PENDING_CALL);
    android_binder_get_diagnostics(&core_diag);
    assert(core_diag.queue_depth_tx == 0U);
    assert(core_diag.queue_depth_reply == 0U);
    assert(android_binder_protocol_close(&f.server.proto) == 0);
}

static void test_server_termination_before_reply(void) {
    printf("  [4] Server termination before reply...\n");

    fixture_t f;
    setup_fixture(&f, 630);
    uint8_t payload[3] = { 0xAA, 0xBB, 0xCC };
    assert(send_and_drain(&f.client, 1, 0x30U, payload, sizeof(payload)) == 0);
    bp_bwr_t bwr;
    assert(bp_ctx_read(&f.server, 512, &bwr) == 0);
    bp_event_t ev[BP_MAX_EVENTS];
    assert(bp_parse_events(&f.server, (uint32_t)bwr.read_consumed, ev,
                           BP_MAX_EVENTS) == 1);
    for (int _fi = 0; _fi < 1; _fi++) if (ev[_fi].data_buffer) bp_free_buffer(&f.server, ev[_fi].data_buffer);

    assert(android_binder_protocol_process_exit(&f.server.proto) == 0);
    assert(bp_ctx_read(&f.client, 512, &bwr) == 0);
    int n = bp_parse_events(&f.client, (uint32_t)bwr.read_consumed, ev,
                            BP_MAX_EVENTS);
    if (n > 0) for (int _fi = 0; _fi < n; _fi++) if (ev[_fi].data_buffer) bp_free_buffer(&f.client, ev[_fi].data_buffer);
    assert(n == 1);
    assert(ev[0].cmd == ANDROID_BINDER_BR_DEAD_REPLY);

    android_binder_protocol_diagnostics_t diag;
    android_binder_get_protocol_diagnostics(&f.client.proto, &diag);
    assert(diag.dead_replies_delivered == 1U);
    assert(diag.pending_replies == 0U);

    /* Client can observe the node is gone. */
    assert(send_and_drain(&f.client, 1, 0x31U, payload, sizeof(payload)) ==
           ANDROID_BINDER_PROTO_ERR_BAD_HANDLE);

    /* Server exit before the transaction is delivered also fails the client. */
    setup_fixture(&f, 631);
    assert(send_and_drain(&f.client, 1, 0x32U, payload, sizeof(payload)) == 0);
    assert(android_binder_protocol_close(&f.server.proto) == 0);
    android_binder_diagnostics_t core_diag;
    android_binder_get_diagnostics(&core_diag);
    assert(core_diag.queue_depth_tx == 0U);
    assert(bp_ctx_read(&f.client, 512, &bwr) == 0);
    n = bp_parse_events(&f.client, (uint32_t)bwr.read_consumed, ev,
                        BP_MAX_EVENTS);
    if (n > 0) for (int _fi = 0; _fi < n; _fi++) if (ev[_fi].data_buffer) bp_free_buffer(&f.client, ev[_fi].data_buffer);
    assert(n == 1);
    assert(ev[0].cmd == ANDROID_BINDER_BR_DEAD_REPLY);
}

static void test_late_and_duplicate_replies(void) {
    printf("  [5] Late and duplicate replies...\n");

    fixture_t f;
    setup_fixture(&f, 640);
    uint8_t payload = 0x5AU;
    uint8_t r1 = 0x61U;
    uint8_t r2 = 0x62U;
    bp_bwr_t bwr;
    bp_event_t ev[BP_MAX_EVENTS];

    assert(send_and_drain(&f.client, 1, 0x40U, &payload, 1U) == 0);
    assert(bp_ctx_read(&f.server, 512, &bwr) == 0);
    assert(bp_parse_events(&f.server, (uint32_t)bwr.read_consumed, ev,
                           BP_MAX_EVENTS) == 1);
    for (int _fi = 0; _fi < 1; _fi++) if (ev[_fi].data_buffer) bp_free_buffer(&f.server, ev[_fi].data_buffer);
    assert(bp_ctx_reply(&f.server, 0x41U, &r1, 1U, 512, &bwr) == 0);
    assert(bp_parse_events(&f.server, (uint32_t)bwr.read_consumed, ev,
                           BP_MAX_EVENTS) == 1);
    for (int _fi = 0; _fi < 1; _fi++) if (ev[_fi].data_buffer) bp_free_buffer(&f.server, ev[_fi].data_buffer);
    assert(ev[0].cmd == ANDROID_BINDER_BR_TRANSACTION_COMPLETE);

    assert(bp_ctx_read(&f.client, 512, &bwr) == 0);
    assert(bp_parse_events(&f.client, (uint32_t)bwr.read_consumed, ev,
                           BP_MAX_EVENTS) == 1);
    for (int _fi = 0; _fi < 1; _fi++) if (ev[_fi].data_buffer) bp_free_buffer(&f.client, ev[_fi].data_buffer);
    assert(ev[0].cmd == ANDROID_BINDER_BR_REPLY_64);
    assert(ev[0].code == 0x41U);
    assert(ev[0].payload_size == 1U && ev[0].payload[0] == r1);

    /* Duplicate reply is rejected and is not delivered again. */
    assert(bp_ctx_reply(&f.server, 0x42U, &r2, 1U, 512, &bwr) ==
           ANDROID_BINDER_PROTO_ERR_NO_PENDING_CALL);
    assert(bp_ctx_read(&f.client, 512, &bwr) == 0);
    assert(bwr.read_consumed == 0U);
    android_binder_protocol_diagnostics_t sdiag;
    android_binder_get_protocol_diagnostics(&f.server.proto, &sdiag);
    assert(sdiag.duplicate_replies_rejected >= 1U);

    /* Late reply after the client has terminated fails closed. */
    setup_fixture(&f, 641);
    assert(send_and_drain(&f.client, 1, 0x43U, &payload, 1U) == 0);
    assert(bp_ctx_read(&f.server, 512, &bwr) == 0);
    assert(bp_parse_events(&f.server, (uint32_t)bwr.read_consumed, ev,
                           BP_MAX_EVENTS) == 1);
    for (int _fi = 0; _fi < 1; _fi++) if (ev[_fi].data_buffer) bp_free_buffer(&f.server, ev[_fi].data_buffer);
    assert(android_binder_protocol_close(&f.client.proto) == 0);
    assert(bp_ctx_reply(&f.server, 0x44U, &r2, 1U, 512, &bwr) ==
           ANDROID_BINDER_PROTO_ERR_NO_PENDING_CALL);
    assert(android_binder_protocol_close(&f.server.proto) == 0);
}

static void test_context_manager_termination_and_replacement(void) {
    printf("  [6] Context-manager termination and replacement...\n");
    reset_all();

    android_binder_handle_t root;
    memset(&root, 0, sizeof(root));
    root.service_id = 0U;
    root.home_core = 0U;
    root.generation = 0U;
    root.rights_flags = ANDROID_BINDER_RIGHT_MASK;

    bp_user_t u1, u2;
    bp_user_init(&u1, 0x10000000ULL);
    bp_user_init(&u2, 0x30000000ULL);
    bp_ctx_t mgr1, mgr2;
    assert(bp_ctx_init(&mgr1, &u1, ANDROID_BINDER_ABI_ARM32,
                       ANDROID_BINDER_DOMAIN_BINDER, 1, 0,
                       ANDROID_SEC_SID_SERVICEMANAGER, 0) == 0);
    assert(android_binder_protocol_set_service(&mgr1.proto, &root) == 0);
    assert(android_binder_protocol_ioctl(&mgr1.proto,
                                         ANDROID_BINDER_CMD_SET_CONTEXT_MGR, 0) == 0);
    assert(mgr1.proto.is_context_manager == 1);

    assert(bp_ctx_init(&mgr2, &u2, ANDROID_BINDER_ABI_ARM32,
                       ANDROID_BINDER_DOMAIN_BINDER, 2, 0,
                       ANDROID_SEC_SID_INIT, 0) == 0);
    assert(android_binder_protocol_set_service(&mgr2.proto, &root) == 0);
    assert(android_binder_protocol_ioctl(&mgr2.proto,
                                         ANDROID_BINDER_CMD_SET_CONTEXT_MGR, 0) ==
           ANDROID_BINDER_PROTO_ERR_BUSY);

    assert(android_binder_protocol_close(&mgr1.proto) == 0);
    assert(mgr1.proto.is_context_manager == 0);
    assert(bp_ctx_init(&mgr1, &u1, ANDROID_BINDER_ABI_ARM32,
                       ANDROID_BINDER_DOMAIN_BINDER, 3, 0,
                       ANDROID_SEC_SID_SERVICEMANAGER, 0) == 0);
    assert(android_binder_protocol_set_service(&mgr1.proto, &root) == 0);
    assert(android_binder_protocol_ioctl(&mgr1.proto,
                                         ANDROID_BINDER_CMD_SET_CONTEXT_MGR, 0) == 0);
    assert(mgr2.proto.is_context_manager == 0);
    assert(mgr1.proto.is_context_manager == 1);
    assert(android_binder_protocol_close(&mgr1.proto) == 0);
    assert(android_binder_protocol_close(&mgr2.proto) == 0);
}

static void test_thread_exit_without_process_termination(void) {
    printf("  [7] Thread exit without process termination...\n");

    fixture_t f;
    setup_fixture(&f, 650);
    uint8_t payload = 0x71U;
    uint8_t reply = 0x72U;
    bp_bwr_t bwr;
    bp_event_t ev[BP_MAX_EVENTS];

    uint32_t mt = 2U;
    bp_put32(f.su.mem + 0x90U, mt);
    assert(android_binder_protocol_ioctl(&f.server.proto,
                                         ANDROID_BINDER_CMD_SET_MAX_THREADS,
                                         f.su.base + 0x90U) == 0);
    uint32_t token = 0U;
    assert(android_binder_protocol_thread_register(&f.server.proto, 2U,
                                                   &token) == 0);
    assert(token == 2U);
    assert(android_binder_protocol_thread_register(&f.server.proto, 3U,
                                                   &token) ==
           ANDROID_BINDER_PROTO_ERR_LIMIT);

    assert(send_and_drain(&f.client, 1, 0x70U, &payload, 1U) == 0);
    assert(bp_ctx_read_thread(&f.server, 2U, 512, &bwr) == 0);
    assert(bp_parse_events(&f.server, (uint32_t)bwr.read_consumed, ev,
                           BP_MAX_EVENTS) == 1);
    for (int _fi = 0; _fi < 1; _fi++) if (ev[_fi].data_buffer) bp_free_buffer(&f.server, ev[_fi].data_buffer);
    assert(ev[0].cmd == ANDROID_BINDER_BR_TRANSACTION_64);

    /* Another thread cannot steal a reply frame it does not own. */
    assert(bp_ctx_reply(&f.server, 0x73U, &reply, 1U, 512, &bwr) ==
           ANDROID_BINDER_PROTO_ERR_NO_PENDING_CALL);

    /* Exiting worker 2 fails its pending client call, not the context. */
    assert(android_binder_protocol_thread_exit(&f.server.proto, 2U) == 0);
    assert(android_binder_protocol_thread_exit(&f.server.proto, 2U) ==
           ANDROID_BINDER_PROTO_ERR_THREAD_EXIT);
    assert(android_binder_protocol_is_active(&f.server.proto) == 1);
    assert(bp_ctx_read_thread(&f.server, 2U, 512, &bwr) ==
           ANDROID_BINDER_PROTO_ERR_THREAD_EXIT);

    assert(bp_ctx_read(&f.client, 512, &bwr) == 0);
    int n = bp_parse_events(&f.client, (uint32_t)bwr.read_consumed, ev,
                            BP_MAX_EVENTS);
    if (n > 0) for (int _fi = 0; _fi < n; _fi++) if (ev[_fi].data_buffer) bp_free_buffer(&f.client, ev[_fi].data_buffer);
    assert(n == 1);
    assert(ev[0].cmd == ANDROID_BINDER_BR_FAILED_REPLY);
    android_binder_protocol_diagnostics_t diag;
    android_binder_get_protocol_diagnostics(&f.client.proto, &diag);
    assert(diag.failed_replies_delivered == 1U);

    /* The primary thread still serves new work in the same process context. */
    assert(send_and_drain(&f.client, 1, 0x74U, &payload, 1U) == 0);
    assert(bp_ctx_read(&f.server, 512, &bwr) == 0);
    assert(bp_parse_events(&f.server, (uint32_t)bwr.read_consumed, ev,
                           BP_MAX_EVENTS) == 1);
    for (int _fi = 0; _fi < 1; _fi++) if (ev[_fi].data_buffer) bp_free_buffer(&f.server, ev[_fi].data_buffer);
    assert(ev[0].cmd == ANDROID_BINDER_BR_TRANSACTION_64);
    assert(ev[0].code == 0x74U);
    assert(bp_ctx_reply(&f.server, 0x75U, &reply, 1U, 512, &bwr) == 0);
    assert(bp_ctx_read(&f.client, 512, &bwr) == 0);
    assert(bp_parse_events(&f.client, (uint32_t)bwr.read_consumed, ev,
                           BP_MAX_EVENTS) == 1);
    for (int _fi = 0; _fi < 1; _fi++) if (ev[_fi].data_buffer) bp_free_buffer(&f.client, ev[_fi].data_buffer);
    assert(ev[0].cmd == ANDROID_BINDER_BR_REPLY_64);
    assert(ev[0].code == 0x75U);

    android_binder_protocol_diagnostics_t sdiag;
    android_binder_get_protocol_diagnostics(&f.server.proto, &sdiag);
    assert(sdiag.thread_exits == 1U);
    assert(sdiag.active_threads == 1U);
    assert(sdiag.reply_stack_depth == 0U);

    /* Exiting the primary thread leaves the context alive until close. */
    assert(android_binder_protocol_thread_exit(&f.server.proto,
                                               ANDROID_BINDER_PROTO_PRIMARY_THREAD_ID) == 0);
    assert(android_binder_protocol_is_active(&f.server.proto) == 1);
    assert(android_binder_protocol_close(&f.server.proto) == 0);
}

static void test_multiple_clients_one_server(void) {
    printf("  [8] Multiple clients communicating with one server...\n");
    reset_all();

    bp_user_t us, u[4];
    bp_user_init(&us, 0x500000000ULL);
    android_binder_handle_t h = register_service(660, 0, 200,
                                                 ANDROID_SEC_SID_SYSTEM_SERVER);
    bp_ctx_t server, c[4];
    assert(bp_ctx_init(&server, &us, ANDROID_BINDER_ABI_X86_64,
                       ANDROID_BINDER_DOMAIN_BINDER, 200, 2000,
                       ANDROID_SEC_SID_SYSTEM_SERVER, 0) == 0);
    assert(android_binder_protocol_set_service(&server.proto, &h) == 0);

    for (uint32_t i = 0; i < 4U; i++) {
        bp_user_init(&u[i], 0x100000000ULL + (uint64_t)i * 0x10000000ULL);
        assert(bp_ctx_init(&c[i], &u[i], ANDROID_BINDER_ABI_X86_64,
                           ANDROID_BINDER_DOMAIN_BINDER, 201U + i,
                           3001U + i, ANDROID_SEC_SID_APP, 0) == 0);
        assert(android_binder_protocol_bind_handle(&c[i].proto, 1, &h) == 0);
    }

    uint8_t payload[4] = { 1, 2, 3, 4 };
    uint8_t reply[4] = { 9, 8, 7, 6 };
    bp_bwr_t bwr;
    bp_event_t ev[BP_MAX_EVENTS];
    for (uint32_t i = 0; i < 4U; i++) {
        uint32_t code = 0x800U + i;
        uint8_t p[4];
        memcpy(p, payload, sizeof(p));
        p[0] = (uint8_t)i;
        assert(send_and_drain(&c[i], 1, code, p, sizeof(p)) == 0);
        assert(bp_ctx_read(&server, 512, &bwr) == 0);
        assert(bp_parse_events(&server, (uint32_t)bwr.read_consumed, ev,
                               BP_MAX_EVENTS) == 1);
    for (int _fi = 0; _fi < 1; _fi++) if (ev[_fi].data_buffer) bp_free_buffer(&server, ev[_fi].data_buffer);
        assert(ev[0].code == code);
        assert(ev[0].sender_pid == 201U + i);
        uint8_t r[4];
        memcpy(r, reply, sizeof(r));
        r[0] = (uint8_t)(0x90U + i);
        assert(bp_ctx_reply(&server, code ^ 0x1000U, r, sizeof(r), 512, &bwr) == 0);
        assert(bp_parse_events(&server, (uint32_t)bwr.read_consumed, ev,
                               BP_MAX_EVENTS) == 1);
    for (int _fi = 0; _fi < 1; _fi++) if (ev[_fi].data_buffer) bp_free_buffer(&server, ev[_fi].data_buffer);
        assert(ev[0].cmd == ANDROID_BINDER_BR_TRANSACTION_COMPLETE);

        assert(bp_ctx_read(&c[i], 512, &bwr) == 0);
        assert(bp_parse_events(&c[i], (uint32_t)bwr.read_consumed, ev,
                               BP_MAX_EVENTS) == 1);
    for (int _fi = 0; _fi < 1; _fi++) if (ev[_fi].data_buffer) bp_free_buffer(&c[i], ev[_fi].data_buffer);
        assert(ev[0].cmd == ANDROID_BINDER_BR_REPLY_64);
        assert(ev[0].code == (code ^ 0x1000U));
        assert(ev[0].payload_size == sizeof(r));
        assert(memcmp(ev[0].payload, r, sizeof(r)) == 0);
    }
    for (uint32_t i = 0; i < 4U; i++) {
        assert(bp_ctx_read(&c[i], 512, &bwr) == 0);
        assert(bwr.read_consumed == 0U);
    }
    assert(android_binder_protocol_close(&server.proto) == 0);
    for (uint32_t i = 0; i < 4U; i++) {
        assert(android_binder_protocol_close(&c[i].proto) == 0);
    }
}

static void test_multiple_workers_reply_isolation(void) {
    printf("  [9] Multiple workers and correct reply isolation...\n");

    fixture_t f;
    setup_fixture(&f, 670);
    bp_user_t u2;
    bp_user_init(&u2, 0x300000000ULL);
    bp_ctx_t c2;
    assert(bp_ctx_init(&c2, &u2, ANDROID_BINDER_ABI_X86_64,
                       ANDROID_BINDER_DOMAIN_BINDER, 102, 1102,
                       ANDROID_SEC_SID_APP, 0) == 0);
    assert(android_binder_protocol_bind_handle(&c2.proto, 1, &f.h) == 0);

    uint32_t token = 0U;
    assert(android_binder_protocol_thread_register(&f.server.proto, 2U,
                                                   &token) == 0);
    assert(android_binder_protocol_thread_register(&f.server.proto, 3U,
                                                   &token) == 0);

    uint8_t p1 = 0xC1U;
    uint8_t p2 = 0xC2U;
    assert(send_and_drain(&f.client, 1, 0x111U, &p1, 1U) == 0);
    assert(send_and_drain(&c2, 1, 0x222U, &p2, 1U) == 0);

    bp_bwr_t bwr;
    bp_event_t ev[BP_MAX_EVENTS];
    /* Worker 2 reads client 1, worker 3 reads client 2. */
    assert(bp_ctx_read_thread(&f.server, 2U, 512, &bwr) == 0);
    assert(bp_parse_events(&f.server, (uint32_t)bwr.read_consumed, ev,
                           BP_MAX_EVENTS) == 1);
    for (int _fi = 0; _fi < 1; _fi++) if (ev[_fi].data_buffer) bp_free_buffer(&f.server, ev[_fi].data_buffer);
    assert(ev[0].code == 0x111U);
    assert(bp_ctx_read_thread(&f.server, 3U, 512, &bwr) == 0);
    assert(bp_parse_events(&f.server, (uint32_t)bwr.read_consumed, ev,
                           BP_MAX_EVENTS) == 1);
    for (int _fi = 0; _fi < 1; _fi++) if (ev[_fi].data_buffer) bp_free_buffer(&f.server, ev[_fi].data_buffer);
    assert(ev[0].code == 0x222U);

    /* Reply out of order: worker 3 replies before worker 2. */
    uint8_t r1 = 0xD1U;
    uint8_t r2 = 0xD2U;
    assert(bp_ctx_reply_thread(&f.server, 3U, 0x922U, &r2, 1U, 512, &bwr) == 0);
    assert(bp_parse_events(&f.server, (uint32_t)bwr.read_consumed, ev,
                           BP_MAX_EVENTS) == 1);
    for (int _fi = 0; _fi < 1; _fi++) if (ev[_fi].data_buffer) bp_free_buffer(&f.server, ev[_fi].data_buffer);
    assert(bp_ctx_reply_thread(&f.server, 2U, 0x911U, &r1, 1U, 512, &bwr) == 0);
    assert(bp_parse_events(&f.server, (uint32_t)bwr.read_consumed, ev,
                           BP_MAX_EVENTS) == 1);
    for (int _fi = 0; _fi < 1; _fi++) if (ev[_fi].data_buffer) bp_free_buffer(&f.server, ev[_fi].data_buffer);

    assert(bp_ctx_read(&f.client, 512, &bwr) == 0);
    assert(bp_parse_events(&f.client, (uint32_t)bwr.read_consumed, ev,
                           BP_MAX_EVENTS) == 1);
    for (int _fi = 0; _fi < 1; _fi++) if (ev[_fi].data_buffer) bp_free_buffer(&f.client, ev[_fi].data_buffer);
    assert(ev[0].cmd == ANDROID_BINDER_BR_REPLY_64);
    assert(ev[0].code == 0x911U && ev[0].payload[0] == r1);
    assert(bp_ctx_read(&c2, 512, &bwr) == 0);
    assert(bp_parse_events(&c2, (uint32_t)bwr.read_consumed, ev,
                           BP_MAX_EVENTS) == 1);
    for (int _fi = 0; _fi < 1; _fi++) if (ev[_fi].data_buffer) bp_free_buffer(&c2, ev[_fi].data_buffer);
    assert(ev[0].cmd == ANDROID_BINDER_BR_REPLY_64);
    assert(ev[0].code == 0x922U && ev[0].payload[0] == r2);

    assert(android_binder_protocol_close(&f.server.proto) == 0);
    assert(android_binder_protocol_close(&f.client.proto) == 0);
    assert(android_binder_protocol_close(&c2.proto) == 0);
}

static void test_cross_domain_rejection(void) {
    printf("  [10] Cross-domain access rejection...\n");
    reset_all();

    android_binder_handle_t h = register_service(680, 0, 60,
                                                 ANDROID_SEC_SID_SYSTEM_SERVER);
    bp_user_t ub, uh, uv;
    bp_user_init(&ub, 0x10000000ULL);
    bp_user_init(&uh, 0x20000000ULL);
    bp_user_init(&uv, 0x30000000ULL);
    bp_ctx_t binder, hw, vendor;
    assert(bp_ctx_init(&binder, &ub, ANDROID_BINDER_ABI_ARM32,
                       ANDROID_BINDER_DOMAIN_BINDER, 60, 0,
                       ANDROID_SEC_SID_INIT, 0) == 0);
    assert(android_binder_protocol_set_service(&binder.proto, &h) == 0);
    assert(bp_ctx_init(&hw, &uh, ANDROID_BINDER_ABI_ARM32,
                       ANDROID_BINDER_DOMAIN_HWBINDER, 61, 0,
                       ANDROID_SEC_SID_APP, 0) == 0);
    assert(bp_ctx_init(&vendor, &uv, ANDROID_BINDER_ABI_ARM32,
                       ANDROID_BINDER_DOMAIN_VNDBINDER, 62, 0,
                       ANDROID_SEC_SID_INIT, 0) == 0);

    /* The same service handle cannot be bound in another domain. */
    assert(android_binder_protocol_bind_handle(&hw.proto, 1, &h) ==
           ANDROID_BINDER_PROTO_ERR_DOMAIN);
    bp_bwr_t bwr;
    assert(bp_ctx_send(&hw, 0, 0x10U, 0U, NULL, 0U, 512, &bwr) ==
           ANDROID_BINDER_PROTO_ERR_BAD_HANDLE);

    /* Independent context manager slots per domain. */
    assert(android_binder_protocol_ioctl(&binder.proto,
                                         ANDROID_BINDER_CMD_SET_CONTEXT_MGR, 0) == 0);
    assert(android_binder_protocol_ioctl(&vendor.proto,
                                         ANDROID_BINDER_CMD_SET_CONTEXT_MGR, 0) ==
           ANDROID_BINDER_PROTO_ERR_NOT_CONFIGURED);
    android_binder_handle_t vh = register_service(681, 0, 62,
                                                  ANDROID_SEC_SID_SYSTEM_SERVER);
    assert(android_binder_protocol_set_service(&vendor.proto, &vh) == 0);
    assert(android_binder_protocol_ioctl(&vendor.proto,
                                         ANDROID_BINDER_CMD_SET_CONTEXT_MGR, 0) == 0);
    assert(binder.proto.is_context_manager == 1);
    assert(vendor.proto.is_context_manager == 1);
    assert(hw.proto.is_context_manager == 0);

    assert(android_binder_protocol_close(&binder.proto) == 0);
    assert(android_binder_protocol_close(&hw.proto) == 0);
    assert(android_binder_protocol_close(&vendor.proto) == 0);
}

static bp_ctx_t g_pool[ANDROID_BINDER_PROTO_MAX_CONTEXTS];

static void test_resource_exhaustion_and_recovery(void) {
    printf("  [11] Resource exhaustion and recovery...\n");
    reset_all();

    bp_user_t u;
    bp_user_init(&u, 0x100000000ULL);
    for (uint32_t i = 0; i < ANDROID_BINDER_PROTO_MAX_CONTEXTS; i++) {
        assert(bp_ctx_init(&g_pool[i], &u, ANDROID_BINDER_ABI_X86_64,
                           ANDROID_BINDER_DOMAIN_BINDER, 1000U + i,
                           1000, ANDROID_SEC_SID_APP, 0) == 0);
    }
    assert(android_binder_protocol_active_context_count() ==
           ANDROID_BINDER_PROTO_MAX_CONTEXTS);
    bp_ctx_t extra;
    assert(bp_ctx_init(&extra, &u, ANDROID_BINDER_ABI_X86_64,
                       ANDROID_BINDER_DOMAIN_BINDER, 1100, 1000,
                       ANDROID_SEC_SID_APP, 0) ==
           ANDROID_BINDER_PROTO_ERR_NO_SPACE);
    assert(android_binder_protocol_close(&g_pool[7].proto) == 0);
    assert(bp_ctx_init(&extra, &u, ANDROID_BINDER_ABI_X86_64,
                       ANDROID_BINDER_DOMAIN_BINDER, 1100, 1000,
                       ANDROID_SEC_SID_APP, 0) == 0);
    for (uint32_t i = 0; i < ANDROID_BINDER_PROTO_MAX_CONTEXTS; i++) {
        if (i != 7U) {
            assert(android_binder_protocol_close(&g_pool[i].proto) == 0);
        }
    }
    assert(android_binder_protocol_close(&extra.proto) == 0);
    assert(android_binder_protocol_active_context_count() == 0U);

    /* Pending-call table exhaustion recovers after client termination. */
    fixture_t f;
    setup_fixture(&f, 690);
    for (uint32_t i = 0; i < ANDROID_BINDER_PROTO_MAX_PENDING_CALLS; i++) {
        bp_bwr_t bwr;
        assert(bp_ctx_send(&f.client, 1, 0x500U + i, 0U, NULL, 0U, 0, &bwr) == 0);
    }
    bp_bwr_t bwr;
    assert(bp_ctx_send(&f.client, 1, 0x5FFU, 0U, NULL, 0U, 0, &bwr) ==
           ANDROID_BINDER_PROTO_ERR_QUEUE_FULL);
    assert(android_binder_protocol_close(&f.client.proto) == 0);
    android_binder_diagnostics_t core_diag;
    android_binder_get_diagnostics(&core_diag);
    assert(core_diag.queue_depth_tx == 0U);

    assert(bp_ctx_init(&f.client, &f.cu, ANDROID_BINDER_ABI_X86_64,
                       ANDROID_BINDER_DOMAIN_BINDER, 105, 1205,
                       ANDROID_SEC_SID_APP, 0) == 0);
    assert(android_binder_protocol_bind_handle(&f.client.proto, 1, &f.h) == 0);
    assert(send_and_drain(&f.client, 1, 0x600U, NULL, 0U) == 0);
    assert(bp_ctx_read(&f.server, 512, &bwr) == 0);
    bp_event_t ev[BP_MAX_EVENTS];
    assert(bp_parse_events(&f.server, (uint32_t)bwr.read_consumed, ev,
                           BP_MAX_EVENTS) == 1);
    for (int _fi = 0; _fi < 1; _fi++) if (ev[_fi].data_buffer) bp_free_buffer(&f.server, ev[_fi].data_buffer);
    assert(ev[0].code == 0x600U);
    assert(android_binder_protocol_close(&f.client.proto) == 0);
    assert(android_binder_protocol_close(&f.server.proto) == 0);
}

static void test_descriptor_adapter_and_final_reference(void) {
    printf("  [12-13] Descriptor close, repeated close and final-reference cleanup...\n");
    reset_all();

    android_binder_fd_table_t table;
    android_binder_fd_table_init(&table);
    bp_user_t u;
    bp_user_init(&u, 0x100000000ULL);

    android_binder_protocol_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.abi = ANDROID_BINDER_ABI_X86_64;
    cfg.caller_sid = ANDROID_SEC_SID_APP;
    cfg.caller_pid = 301;
    cfg.caller_euid = 1301;
    cfg.home_core = 0;
    cfg.copy.from_user = bp_copy_from_cb;
    cfg.copy.to_user = bp_copy_to_cb;
    cfg.copy.user = &u;

    int fd0 = android_binder_fd_open(&table, "binder", &cfg);
    assert(fd0 >= 0);
    int fd1 = android_binder_fd_open(&table, "/dev/hwbinder", &cfg);
    assert(fd1 >= 0);
    int fd2 = android_binder_fd_open(&table, "/dev/vndbinder", &cfg);
    assert(fd2 >= 0);
    assert(android_binder_fd_open(&table, "/dev/unknown", &cfg) ==
           -ANDROID_BINDER_FD_ERRNO_ENOENT);
    assert(android_binder_fd_context(&table, fd0)->domain ==
           ANDROID_BINDER_DOMAIN_BINDER);
    assert(android_binder_fd_context(&table, fd1)->domain ==
           ANDROID_BINDER_DOMAIN_HWBINDER);
    assert(android_binder_fd_context(&table, fd2)->domain ==
           ANDROID_BINDER_DOMAIN_VNDBINDER);

    /* IOCTL path and explicit errno translation. */
    uint64_t ver_addr = u.base + 0x80U;
    assert(android_binder_fd_ioctl(&table, fd0, ANDROID_BINDER_CMD_VERSION,
                                   ver_addr) == 0);
    assert(bp_get32(u.mem + 0x80U) == 8U);
    assert(android_binder_fd_ioctl(&table, fd0, 0xdeadbeefU, ver_addr) ==
           -ANDROID_BINDER_FD_ERRNO_EINVAL);
    assert(android_binder_fd_ioctl(&table, fd0,
                                   ANDROID_BINDER_CMD_SET_IDLE_TIMEOUT,
                                   ver_addr) ==
           -ANDROID_BINDER_FD_ERRNO_ENOSYS);
    assert(android_binder_fd_ioctl(&table, fd0, ANDROID_BINDER_CMD_VERSION,
                                   0) == -ANDROID_BINDER_FD_ERRNO_EINVAL);
    u.fail_to_call = u.to_calls + 1;
    assert(android_binder_fd_ioctl(&table, fd0, ANDROID_BINDER_CMD_VERSION,
                                   ver_addr) ==
           -ANDROID_BINDER_FD_ERRNO_EFAULT);
    u.fail_to_call = -1;
    assert(android_binder_fd_ioctl(&table, 99, ANDROID_BINDER_CMD_VERSION,
                                   ver_addr) ==
           -ANDROID_BINDER_FD_ERRNO_EBADF);

    /* Repetition and final-reference lifecycle. */
    int dup_fd = android_binder_fd_dup(&table, fd0);
    assert(dup_fd >= 0 && dup_fd != fd0);
    assert(android_binder_fd_ref_count(&table, fd0) == 2U);
    assert(android_binder_fd_ref_count(&table, dup_fd) == 2U);
    assert(android_binder_fd_context(&table, fd0) ==
           android_binder_fd_context(&table, dup_fd));
    uint32_t id0 = android_binder_protocol_context_id(
        android_binder_fd_context(&table, fd0));
    assert(id0 != 0U);

    assert(android_binder_fd_close(&table, fd0) == 0);
    assert(android_binder_fd_ioctl(&table, fd0, ANDROID_BINDER_CMD_VERSION,
                                   ver_addr) ==
           -ANDROID_BINDER_FD_ERRNO_EBADF);
    assert(android_binder_fd_close(&table, fd0) ==
           -ANDROID_BINDER_FD_ERRNO_EBADF);
    assert(android_binder_fd_ref_count(&table, dup_fd) == 1U);
    assert(android_binder_protocol_context_lookup(id0) != NULL);
    assert(android_binder_fd_ioctl(&table, dup_fd, ANDROID_BINDER_CMD_VERSION,
                                   ver_addr) == 0);

    assert(android_binder_fd_close(&table, dup_fd) == 0);
    assert(android_binder_fd_close(&table, dup_fd) ==
           -ANDROID_BINDER_FD_ERRNO_EBADF);
    assert(android_binder_protocol_context_lookup(id0) == NULL);
    assert(android_binder_fd_ref_count(&table, dup_fd) == 0U);
    assert(android_binder_fd_context(&table, dup_fd) == NULL);

    /* Descriptor and file limits recover. */
    int opened[ANDROID_BINDER_FD_MAX_DESCRIPTORS];
    int count = 2;
    for (int i = 0; i < count; i++) {
        opened[i] = i == 0 ? fd1 : fd2;
    }
    int extra;
    for (uint32_t i = count; i < ANDROID_BINDER_FD_MAX_OPEN_FILES; i++) {
        extra = android_binder_fd_open(&table, "binder", &cfg);
        assert(extra >= 0);
        opened[count++] = extra;
    }
    assert(android_binder_fd_open(&table, "binder", &cfg) ==
           -ANDROID_BINDER_FD_ERRNO_EMFILE);

    /* Process exit closes only the matching trusted fixture PID. */
    assert(android_binder_fd_release_all(&table) == 0);
    assert(android_binder_protocol_active_context_count() == 0U);

    int fda = android_binder_fd_open(&table, "binder", &cfg);
    assert(fda >= 0);
    int fddup = android_binder_fd_dup(&table, fda);
    assert(fddup >= 0);
    android_binder_protocol_config_t cfg2 = cfg;
    cfg2.caller_pid = 302;
    int fdother = android_binder_fd_open(&table, "binder", &cfg2);
    assert(fdother >= 0);
    uint32_t ida = android_binder_protocol_context_id(
        android_binder_fd_context(&table, fda));
    uint32_t idother = android_binder_protocol_context_id(
        android_binder_fd_context(&table, fdother));
    assert(android_binder_fd_process_exit(&table, 301) == 2);
    assert(android_binder_protocol_context_lookup(ida) == NULL);
    assert(android_binder_protocol_context_lookup(idother) != NULL);
    assert(android_binder_fd_close(&table, fda) ==
           -ANDROID_BINDER_FD_ERRNO_EBADF);
    assert(android_binder_fd_close(&table, fddup) ==
           -ANDROID_BINDER_FD_ERRNO_EBADF);
    assert(android_binder_fd_ioctl(&table, fdother,
                                   ANDROID_BINDER_CMD_VERSION, ver_addr) == 0);
    assert(android_binder_fd_release_all(&table) == 0);
    assert(android_binder_protocol_context_lookup(idother) == NULL);
    assert(android_binder_protocol_active_context_count() == 0U);
}

static void test_user_copy_failure_during_shutdown(void) {
    printf("  [14] User-copy failure while delivering shutdown failure...\n");

    fixture_t f;
    setup_fixture(&f, 700);
    uint8_t payload = 0x44U;
    assert(send_and_drain(&f.client, 1, 0x140U, &payload, 1U) == 0);
    bp_bwr_t bwr;
    bp_event_t ev[BP_MAX_EVENTS];
    assert(bp_ctx_read(&f.server, 512, &bwr) == 0);
    assert(bp_parse_events(&f.server, (uint32_t)bwr.read_consumed, ev,
                           BP_MAX_EVENTS) == 1);
    for (int _fi = 0; _fi < 1; _fi++) if (ev[_fi].data_buffer) bp_free_buffer(&f.server, ev[_fi].data_buffer);
    assert(android_binder_protocol_close(&f.server.proto) == 0);

    android_binder_protocol_diagnostics_t diag;
    android_binder_get_protocol_diagnostics(&f.client.proto, &diag);
    assert(diag.pending_replies == 0U);

    f.cu.fail_to_call = f.cu.to_calls + 1;
    f.cu.partial_to_fail = 1;
    assert(bp_ctx_read(&f.client, 512, &bwr) ==
           ANDROID_BINDER_PROTO_ERR_FAULT);
    assert(bwr.read_consumed == 0U);
    f.cu.fail_to_call = -1;
    f.cu.partial_to_fail = 0;

    /* The death failure was not consumed by the failed copy. */
    assert(bp_ctx_read(&f.client, 512, &bwr) == 0);
    assert(bp_parse_events(&f.client, (uint32_t)bwr.read_consumed, ev,
                           BP_MAX_EVENTS) == 1);
    for (int _fi = 0; _fi < 1; _fi++) if (ev[_fi].data_buffer) bp_free_buffer(&f.client, ev[_fi].data_buffer);
    assert(ev[0].cmd == ANDROID_BINDER_BR_DEAD_REPLY);
    android_binder_get_protocol_diagnostics(&f.client.proto, &diag);
    assert(diag.dead_replies_delivered == 1U);
}

static uint32_t g_rng_state = 0x13579BDFU;

static uint32_t next_rng(void) {
    uint32_t x = g_rng_state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    g_rng_state = x;
    return x;
}

static bp_ctx_t g_rand_clients[6];
static bp_user_t g_rand_users[6];

static void test_randomized_lifecycle(void) {
    printf("  [15] Randomized context creation, transactions and destruction...\n");
    reset_all();
    g_rng_state = 0x13579BDFU;

    bp_user_t su;
    bp_user_init(&su, 0x700000000ULL);
    android_binder_handle_t h = register_service(710, 0, 250,
                                                 ANDROID_SEC_SID_SYSTEM_SERVER);
    bp_ctx_t server;
    assert(bp_ctx_init(&server, &su, ANDROID_BINDER_ABI_X86_64,
                       ANDROID_BINDER_DOMAIN_BINDER, 250, 2500,
                       ANDROID_SEC_SID_SYSTEM_SERVER, 0) == 0);
    assert(android_binder_protocol_set_service(&server.proto, &h) == 0);

    int active[6];
    uint32_t last_id[6];
    memset(active, 0, sizeof(active));
    memset(last_id, 0, sizeof(last_id));

    for (uint32_t iter = 0; iter < 400U; iter++) {
        uint32_t slot = next_rng() % 6U;
        if (!active[slot]) {
            bp_user_init(&g_rand_users[slot],
                         0x100000000ULL + (uint64_t)slot * 0x10000000ULL);
            assert(bp_ctx_init(&g_rand_clients[slot], &g_rand_users[slot],
                               ANDROID_BINDER_ABI_X86_64,
                               ANDROID_BINDER_DOMAIN_BINDER,
                               600U + slot, 1600U + slot,
                               ANDROID_SEC_SID_APP, 0) == 0);
            assert(android_binder_protocol_bind_handle(
                       &g_rand_clients[slot].proto, 1, &h) == 0);
            if (last_id[slot] != 0U) {
                assert(android_binder_protocol_context_lookup(last_id[slot]) == NULL);
            }
            last_id[slot] = android_binder_protocol_context_id(
                &g_rand_clients[slot].proto);
            active[slot] = 1;
        }

        if ((next_rng() & 1U) == 0U) {
            uint32_t code = 0x2000U + (next_rng() & 0x3FFU);
            uint8_t p[8];
            for (size_t i = 0; i < sizeof(p); i++) {
                p[i] = (uint8_t)next_rng();
            }
            int rc = send_and_drain(&g_rand_clients[slot], 1, code,
                                    p, sizeof(p));
            assert(rc == 0 || rc == ANDROID_BINDER_PROTO_ERR_QUEUE_FULL);
            if (rc == 0 && (next_rng() & 1U) == 0U) {
                bp_bwr_t bwr;
                bp_event_t ev[BP_MAX_EVENTS];
                int rrc = bp_ctx_read(&server, 512, &bwr);
                assert(rrc == 0 || rrc == ANDROID_BINDER_PROTO_ERR_BUSY);
                if (rrc == 0) {
                    int n = bp_parse_events(&server,
                                            (uint32_t)bwr.read_consumed,
                                            ev, BP_MAX_EVENTS);
    if (n > 0) for (int _fi = 0; _fi < n; _fi++) if (ev[_fi].data_buffer) bp_free_buffer(&server, ev[_fi].data_buffer);
                    assert(n >= 0);
                    for (int e = 0; e < n; e++) {
                        if (ev[e].cmd == ANDROID_BINDER_BR_TRANSACTION_64) {
                            uint8_t r = 0x55U;
                            (void)bp_ctx_reply(&server, ev[e].code ^ 0x800U,
                                               &r, 1U, 512, &bwr);
                        }
                    }
                }
                /* Client may have a pending reply; consume it if present. */
                if (active[slot] &&
                    android_binder_protocol_is_active(&g_rand_clients[slot].proto)) {
                    (void)bp_ctx_read(&g_rand_clients[slot], 512, &bwr);
                }
            } else if (rc == 0) {
                assert(android_binder_protocol_close(
                           &g_rand_clients[slot].proto) == 0);
                active[slot] = 0;
            }
        } else {
            assert(android_binder_protocol_close(
                       &g_rand_clients[slot].proto) == 0);
            active[slot] = 0;
        }
        assert(android_binder_protocol_active_context_count() <=
               ANDROID_BINDER_PROTO_MAX_CONTEXTS);
        assert(android_binder_protocol_active_context_count() <= 7U);
    }

    for (uint32_t i = 0; i < 6U; i++) {
        if (active[i]) {
            assert(android_binder_protocol_close(
                       &g_rand_clients[i].proto) == 0);
        }
    }
    /* Drain any queued work before closing the server. */
    bp_bwr_t bwr;
    bp_event_t ev[BP_MAX_EVENTS];
    for (int i = 0; i < ANDROID_BINDER_QUEUE_CAPACITY; i++) {
        if (bp_ctx_read(&server, 512, &bwr) != 0) {
            break;
        }
        if (bwr.read_consumed == 0U) {
            break;
        }
        (void)bp_parse_events(&server, (uint32_t)bwr.read_consumed, ev,
                              BP_MAX_EVENTS);
    }
    assert(android_binder_protocol_close(&server.proto) == 0);
    assert(android_binder_protocol_active_context_count() == 0U);
    android_binder_diagnostics_t core_diag;
    android_binder_get_diagnostics(&core_diag);
    assert(core_diag.queue_depth_tx == 0U);
    assert(core_diag.queue_depth_reply == 0U);
}

static void test_ten_thousand_cycles_measurement(void) {
    printf("  [16] 10,000 repeated transaction/reply cycles...\n");

    fixture_t f;
    setup_fixture(&f, 720);
    const uint32_t cycles = 10000U;
    uint8_t payload[16];
    memset(payload, 0x5A, sizeof(payload));
    uint8_t reply[16];
    memset(reply, 0xA5, sizeof(reply));
    bp_bwr_t bwr;
    bp_event_t ev[BP_MAX_EVENTS];

    struct timespec start, end;
    clock_gettime(CLOCK_MONOTONIC, &start);
    for (uint32_t i = 0; i < cycles; i++) {
        uint32_t code = 0x3000U + (i & 0xfffU);
        assert(send_and_drain(&f.client, 1, code, payload, sizeof(payload)) == 0);
        assert(bp_ctx_read(&f.server, 512, &bwr) == 0);
        assert(bp_parse_events(&f.server, (uint32_t)bwr.read_consumed, ev,
                               BP_MAX_EVENTS) == 1);
    for (int _fi = 0; _fi < 1; _fi++) if (ev[_fi].data_buffer) bp_free_buffer(&f.server, ev[_fi].data_buffer);
        assert(ev[0].cmd == ANDROID_BINDER_BR_TRANSACTION_64);
        assert(ev[0].code == code);
        assert(ev[0].payload_size == sizeof(payload));
        assert(memcmp(ev[0].payload, payload, sizeof(payload)) == 0);

        assert(bp_ctx_reply(&f.server, code ^ 0xFFFFU, reply, sizeof(reply),
                            512, &bwr) == 0);
        assert(bp_parse_events(&f.server, (uint32_t)bwr.read_consumed, ev,
                               BP_MAX_EVENTS) == 1);
    for (int _fi = 0; _fi < 1; _fi++) if (ev[_fi].data_buffer) bp_free_buffer(&f.server, ev[_fi].data_buffer);
        assert(ev[0].cmd == ANDROID_BINDER_BR_TRANSACTION_COMPLETE);

        assert(bp_ctx_read(&f.client, 512, &bwr) == 0);
        assert(bp_parse_events(&f.client, (uint32_t)bwr.read_consumed, ev,
                               BP_MAX_EVENTS) == 1);
    for (int _fi = 0; _fi < 1; _fi++) if (ev[_fi].data_buffer) bp_free_buffer(&f.client, ev[_fi].data_buffer);
        assert(ev[0].cmd == ANDROID_BINDER_BR_REPLY_64);
        assert(ev[0].code == (code ^ 0xFFFFU));
        assert(ev[0].payload_size == sizeof(reply));
        assert(memcmp(ev[0].payload, reply, sizeof(reply)) == 0);
    }
    clock_gettime(CLOCK_MONOTONIC, &end);
    uint64_t elapsed_ns =
        (uint64_t)(end.tv_sec - start.tv_sec) * 1000000000ULL +
        (uint64_t)(end.tv_nsec - start.tv_nsec);
    if (elapsed_ns == 0U) {
        elapsed_ns = 1U;
    }
    printf("    10k lifecycle cycles: elapsed_ns=%llu ns_per_cycle=%.1f cycles_per_sec=%.0f\n",
           (unsigned long long)elapsed_ns,
           (double)elapsed_ns / (double)cycles,
           1e9 / ((double)elapsed_ns / (double)cycles));

    android_binder_protocol_diagnostics_t pdiag;
    android_binder_get_protocol_diagnostics(&f.client.proto, &pdiag);
    assert(pdiag.transactions_sent == cycles);
    android_binder_get_protocol_diagnostics(&f.server.proto, &pdiag);
    assert(pdiag.replies_sent == cycles);
    assert(pdiag.reply_stack_depth == 0U);
    assert(android_binder_protocol_close(&f.client.proto) == 0);
    assert(android_binder_protocol_close(&f.server.proto) == 0);
}

static void test_memory_report(void) {
    printf("  Static protocol state bytes: %u\n",
           android_binder_protocol_static_state_bytes());
    printf("  Protocol context bytes: %zu, thread record bytes: %zu\n",
           sizeof(android_binder_protocol_t),
           sizeof(android_binder_protocol_thread_t));
    printf("  FD adapter table bytes: %zu\n",
           sizeof(android_binder_fd_table_t));
    assert(android_binder_protocol_static_state_bytes() > 0U);
}

int main(void) {
    printf("Running test_android_binder_lifecycle (Binder lifecycle and recovery suite)...\n");

    test_context_init_and_repeated_destruction();
    test_stale_context_identity_after_reuse();
    test_client_termination_with_pending_calls();
    test_server_termination_before_reply();
    test_late_and_duplicate_replies();
    test_context_manager_termination_and_replacement();
    test_thread_exit_without_process_termination();
    test_multiple_clients_one_server();
    test_multiple_workers_reply_isolation();
    test_cross_domain_rejection();
    test_resource_exhaustion_and_recovery();
    test_descriptor_adapter_and_final_reference();
    test_user_copy_failure_during_shutdown();
    test_randomized_lifecycle();
    test_ten_thousand_cycles_measurement();
    test_memory_report();

    printf("test_android_binder_lifecycle passed!\n");
    return 0;
}
