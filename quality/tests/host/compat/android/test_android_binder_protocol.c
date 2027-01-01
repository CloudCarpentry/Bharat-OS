#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <string.h>
#include <assert.h>
#include <time.h>
#include "binder_protocol_host_support.h"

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
    assert(h.service_id == service_id);
    assert(h.home_core == core);
    return h;
}

static void setup_fixture(fixture_t* f, android_binder_abi_t abi,
                          uint32_t service_id) {
    reset_all();
    memset(f, 0, sizeof(*f));
    uint64_t cbase = bp_abi_is64(abi) ? 0x100000000ULL : 0x10000000ULL;
    uint64_t sbase = bp_abi_is64(abi) ? 0x200000000ULL : 0x20000000ULL;
    bp_user_init(&f->cu, cbase);
    bp_user_init(&f->su, sbase);
    f->h = register_service(service_id, 0, 50, ANDROID_SEC_SID_SYSTEM_SERVER);
    assert(bp_ctx_init(&f->server, &f->su, abi, ANDROID_BINDER_DOMAIN_BINDER,
                       50, 1000, ANDROID_SEC_SID_SYSTEM_SERVER, 0) == 0);
    assert(android_binder_protocol_set_service(&f->server.proto, &f->h) == 0);
    assert(bp_ctx_init(&f->client, &f->cu, abi, ANDROID_BINDER_DOMAIN_BINDER,
                       101, 1101, ANDROID_SEC_SID_APP, 0) == 0);
    assert(android_binder_protocol_bind_handle(&f->client.proto, 1, &f->h) == 0);
}

static uint32_t off_code(android_binder_abi_t abi) {
    return bp_abi_is64(abi) ? 16U : 8U;
}
static uint32_t off_flags(android_binder_abi_t abi) {
    return bp_abi_is64(abi) ? 20U : 12U;
}
static uint32_t off_data_size(android_binder_abi_t abi) {
    return bp_abi_is64(abi) ? 32U : 24U;
}
static uint32_t off_offsets_size(android_binder_abi_t abi) {
    return bp_abi_is64(abi) ? 40U : 28U;
}
static uint32_t off_data_buffer(android_binder_abi_t abi) {
    return bp_abi_is64(abi) ? 48U : 32U;
}
static uint32_t off_data_offsets(android_binder_abi_t abi) {
    return bp_abi_is64(abi) ? 56U : 36U;
}

static void patch_u64(android_binder_abi_t abi, uint8_t* p, uint32_t off,
                      uint64_t value) {
    if (bp_abi_is64(abi)) {
        bp_put64(p + off, value);
    } else {
        bp_put32(p + off, (uint32_t)value);
    }
}

static int raw_write(bp_ctx_t* c, const uint8_t* wbuf, uint32_t wlen,
                     uint32_t read_size, bp_bwr_t* out_bwr) {
    bp_user_t* u = c->user;
    if (wlen > 0U) {
        memcpy(u->mem + BP_WRITE_OFF, wbuf, wlen);
    }
    bp_bwr_t b;
    memset(&b, 0, sizeof(b));
    b.write_size = wlen;
    b.write_buffer = wlen > 0U ? u->base + BP_WRITE_OFF : 0U;
    b.read_size = read_size;
    b.read_buffer = read_size > 0U ? u->base + BP_READ_OFF : 0U;
    uint8_t raw[ANDROID_BINDER_BWR_SIZE_64];
    memset(raw, 0, sizeof(raw));
    bp_put_bwr(c->abi, raw, &b);
    memcpy(u->mem + BP_BWR_OFF, raw, bp_bwr_size(c->abi));
    int rc = android_binder_protocol_ioctl(&c->proto, bp_wr_cmd(c->abi),
                                           u->base + BP_BWR_OFF);
    bp_get_bwr(c->abi, u->mem + BP_BWR_OFF, out_bwr);
    return rc;
}

static void test_abi_layouts_and_version(void) {
    printf("  Testing 32-bit and 64-bit ABI layouts and BINDER_VERSION...\n");

    const android_binder_abi_t abis[] = {
        ANDROID_BINDER_ABI_X86_64, ANDROID_BINDER_ABI_ARM64,
        ANDROID_BINDER_ABI_RISCV64, ANDROID_BINDER_ABI_ARM32,
        ANDROID_BINDER_ABI_RISCV32
    };
    for (size_t i = 0; i < sizeof(abis) / sizeof(abis[0]); i++) {
        android_binder_abi_t abi = abis[i];
        reset_all();
        bp_user_t u;
        uint64_t base = bp_abi_is64(abi) ? 0x100000000ULL : 0x10000000ULL;
        bp_user_init(&u, base);
        bp_ctx_t c;
        assert(bp_ctx_init(&c, &u, abi, ANDROID_BINDER_DOMAIN_BINDER,
                           10, 1000, ANDROID_SEC_SID_APP, 0) == 0);

        assert(bp_bwr_size(abi) == (bp_abi_is64(abi) ? 48U : 24U));
        assert(bp_txn_size(abi) == (bp_abi_is64(abi) ? 64U : 40U));

        uint64_t ver_addr = base + 0x80U;
        int rc = android_binder_protocol_ioctl(&c.proto,
                                               ANDROID_BINDER_CMD_VERSION,
                                               ver_addr);
        assert(rc == 0);
        uint32_t expected = bp_abi_is64(abi) ? 8U : 7U;
        assert(bp_get32(u.mem + 0x80U) == expected);

        /* A 32-bit userspace address is rejected on a 32-bit ABI. */
        if (!bp_abi_is64(abi)) {
            assert(android_binder_protocol_ioctl(&c.proto,
                                                 ANDROID_BINDER_CMD_VERSION,
                                                 0x100000000ULL) ==
                   ANDROID_BINDER_PROTO_ERR_OVERFLOW);
        }

        /* NULL version pointer fails closed. */
        assert(android_binder_protocol_ioctl(&c.proto,
                                             ANDROID_BINDER_CMD_VERSION, 0) ==
               ANDROID_BINDER_PROTO_ERR_MALFORMED);

        /* Wrong encoded ioctl size is a bad command. */
        assert(android_binder_protocol_ioctl(&c.proto, 0xc0086209UL,
                                             ver_addr) ==
               ANDROID_BINDER_PROTO_ERR_BAD_COMMAND);
        assert(android_binder_protocol_ioctl(&c.proto, 0xdeadbeefUL,
                                             ver_addr) ==
               ANDROID_BINDER_PROTO_ERR_BAD_COMMAND);

        /* A BINDER_WRITE_READ command from the other pointer width is rejected. */
        uint64_t wrong_bwr = bp_abi_is64(abi)
                                 ? ANDROID_BINDER_CMD_WRITE_READ_32
                                 : ANDROID_BINDER_CMD_WRITE_READ_64;
        assert(android_binder_protocol_ioctl(&c.proto, wrong_bwr,
                                             base + BP_BWR_OFF) ==
               ANDROID_BINDER_PROTO_ERR_BAD_COMMAND);
    }
}

static void test_ioctl_controls_and_security(void) {
    printf("  Testing ioctl controls, context-manager authorization and limits...\n");

    reset_all();
    bp_user_t u;
    bp_user_init(&u, 0x10000000ULL);
    bp_ctx_t c;
    assert(bp_ctx_init(&c, &u, ANDROID_BINDER_ABI_ARM32,
                       ANDROID_BINDER_DOMAIN_BINDER, 11, 1101,
                       ANDROID_SEC_SID_APP, 0) == 0);

    /* SET_MAX_THREADS copies and bounds its argument. */
    uint64_t mt_addr = u.base + 0x90U;
    bp_put32(u.mem + 0x90U, 4U);
    assert(android_binder_protocol_ioctl(&c.proto,
                                         ANDROID_BINDER_CMD_SET_MAX_THREADS,
                                         mt_addr) == 0);
    assert(c.proto.max_threads == 4U);
    bp_put32(u.mem + 0x90U, ANDROID_BINDER_PROTO_MAX_THREADS + 1U);
    assert(android_binder_protocol_ioctl(&c.proto,
                                         ANDROID_BINDER_CMD_SET_MAX_THREADS,
                                         mt_addr) ==
           ANDROID_BINDER_PROTO_ERR_LIMIT);
    assert(android_binder_protocol_ioctl(&c.proto,
                                         ANDROID_BINDER_CMD_SET_MAX_THREADS,
                                         0) ==
           ANDROID_BINDER_PROTO_ERR_MALFORMED);

    /* Unsupported known ioctl and unknown command both fail explicitly. */
    assert(android_binder_protocol_ioctl(&c.proto,
                                         ANDROID_BINDER_CMD_SET_IDLE_TIMEOUT,
                                         mt_addr) ==
           ANDROID_BINDER_PROTO_ERR_UNSUPPORTED);
    assert(android_binder_protocol_ioctl(&c.proto, 0x12345678UL,
                                         mt_addr) ==
           ANDROID_BINDER_PROTO_ERR_BAD_COMMAND);
    assert(android_binder_protocol_ioctl(&c.proto,
                                         (uint64_t)0x100000000ULL, mt_addr) ==
           ANDROID_BINDER_PROTO_ERR_BAD_COMMAND);

    /* An application cannot become the context manager. */
    assert(android_binder_protocol_ioctl(&c.proto,
                                         ANDROID_BINDER_CMD_SET_CONTEXT_MGR,
                                         0) ==
           ANDROID_BINDER_PROTO_ERR_ACCESS_DENIED);

    /* Authorized bootstrap service manager registers once per domain. */
    reset_all();
    android_binder_handle_t root;
    memset(&root, 0, sizeof(root));
    root.service_id = 0U;
    root.home_core = 0U;
    root.generation = 0U;
    root.rights_flags = ANDROID_BINDER_RIGHT_MASK;

    bp_user_init(&u, 0x10000000ULL);
    bp_ctx_t mgr;
    assert(bp_ctx_init(&mgr, &u, ANDROID_BINDER_ABI_ARM32,
                       ANDROID_BINDER_DOMAIN_BINDER, 1, 0,
                       ANDROID_SEC_SID_SERVICEMANAGER, 0) == 0);
    assert(android_binder_protocol_set_service(&mgr.proto, &root) == 0);
    assert(android_binder_protocol_ioctl(&mgr.proto,
                                         ANDROID_BINDER_CMD_SET_CONTEXT_MGR,
                                         0) == 0);
    assert(mgr.proto.is_context_manager == 1);

    /* A second context manager in the same domain is rejected as busy. */
    reset_all();
    bp_user_init(&u, 0x10000000ULL);
    bp_user_t u2;
    bp_user_init(&u2, 0x30000000ULL);
    assert(bp_ctx_init(&mgr, &u, ANDROID_BINDER_ABI_ARM32,
                       ANDROID_BINDER_DOMAIN_BINDER, 1, 0,
                       ANDROID_SEC_SID_SERVICEMANAGER, 0) == 0);
    assert(android_binder_protocol_set_service(&mgr.proto, &root) == 0);
    assert(android_binder_protocol_ioctl(&mgr.proto,
                                         ANDROID_BINDER_CMD_SET_CONTEXT_MGR,
                                         0) == 0);
    android_binder_handle_t h2 = register_service(901, 0, 2,
                                                  ANDROID_SEC_SID_SYSTEM_SERVER);
    bp_ctx_t mgr2;
    assert(bp_ctx_init(&mgr2, &u2, ANDROID_BINDER_ABI_ARM32,
                       ANDROID_BINDER_DOMAIN_BINDER, 2, 0,
                       ANDROID_SEC_SID_INIT, 0) == 0);
    assert(android_binder_protocol_set_service(&mgr2.proto, &h2) == 0);
    assert(android_binder_protocol_ioctl(&mgr2.proto,
                                         ANDROID_BINDER_CMD_SET_CONTEXT_MGR,
                                         0) ==
           ANDROID_BINDER_PROTO_ERR_BUSY);

    /* A different device domain has an independent manager slot. */
    bp_user_init(&u2, 0x30000000ULL);
    assert(bp_ctx_init(&mgr2, &u2, ANDROID_BINDER_ABI_ARM32,
                       ANDROID_BINDER_DOMAIN_HWBINDER, 2, 0,
                       ANDROID_SEC_SID_INIT, 0) == 0);
    android_binder_handle_t hw = register_service(902, 0, 2,
                                                  ANDROID_SEC_SID_SYSTEM_SERVER);
    assert(android_binder_protocol_set_service(&mgr2.proto, &hw) == 0);
    assert(android_binder_protocol_ioctl(&mgr2.proto,
                                         ANDROID_BINDER_CMD_SET_CONTEXT_MGR,
                                         0) == 0);

    /* Thread exit is explicit and disables further WriteRead work. */
    assert(android_binder_protocol_ioctl(&mgr2.proto,
                                         ANDROID_BINDER_CMD_THREAD_EXIT,
                                         0) == 0);
    assert(android_binder_protocol_ioctl(&mgr2.proto,
                                         ANDROID_BINDER_CMD_THREAD_EXIT,
                                         0) ==
           ANDROID_BINDER_PROTO_ERR_THREAD_EXIT);
    bp_bwr_t bwr;
    assert(bp_ctx_read(&mgr2, 64, &bwr) ==
           ANDROID_BINDER_PROTO_ERR_THREAD_EXIT);

    /* Invalid configuration fails closed. */
    bp_ctx_t bad;
    memset(&bad, 0, sizeof(bad));
    android_binder_protocol_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.abi = ANDROID_BINDER_ABI_MAX;
    cfg.domain = ANDROID_BINDER_DOMAIN_BINDER;
    cfg.caller_sid = ANDROID_SEC_SID_APP;
    cfg.caller_pid = 1;
    assert(android_binder_protocol_init(&bad.proto, &cfg) ==
           ANDROID_BINDER_PROTO_ERR_BAD_ABI);
    cfg.abi = ANDROID_BINDER_ABI_X86_64;
    cfg.domain = ANDROID_BINDER_DOMAIN_MAX;
    assert(android_binder_protocol_init(&bad.proto, &cfg) ==
           ANDROID_BINDER_PROTO_ERR_BAD_DOMAIN);
    cfg.domain = ANDROID_BINDER_DOMAIN_BINDER;
    cfg.caller_sid = ANDROID_SEC_SID_INVALID;
    assert(android_binder_protocol_init(&bad.proto, &cfg) ==
           ANDROID_BINDER_PROTO_ERR_ACCESS_DENIED);
    cfg.caller_sid = ANDROID_SEC_SID_APP;
    assert(android_binder_protocol_init(&bad.proto, &cfg) ==
           ANDROID_BINDER_PROTO_ERR_INVALID_PARAM);
}

static void run_roundtrip_for_abi(android_binder_abi_t abi) {
    fixture_t f;
    setup_fixture(&f, abi, 600);

    uint8_t payload[] = { 0xDE, 0xAD, 0xBE, 0xEF, 0x01, 0x02, 0x03 };
    bp_bwr_t bwr;
    int rc = bp_ctx_send(&f.client, 1, 0x1234U, 0U,
                         payload, sizeof(payload), 512, &bwr);
    assert(rc == 0);
    assert(bwr.write_consumed == 4U + bp_txn_size(abi));
    assert(bwr.read_consumed == 4U);
    bp_event_t ev[BP_MAX_EVENTS];
    int n = bp_parse_events(&f.client, (uint32_t)bwr.read_consumed,
                            ev, BP_MAX_EVENTS);
    if (n > 0) for (int _fi = 0; _fi < n; _fi++) if (ev[_fi].data_buffer) bp_free_buffer(&f.client, ev[_fi].data_buffer);
    assert(n == 1);
    assert(ev[0].cmd == ANDROID_BINDER_BR_TRANSACTION_COMPLETE);

    rc = bp_ctx_read(&f.server, 512, &bwr);
    assert(rc == 0);
    assert(bwr.read_consumed == 4U + bp_txn_size(abi) + 8U);
    n = bp_parse_events(&f.server, (uint32_t)bwr.read_consumed,
                        ev, BP_MAX_EVENTS);
    if (n > 0) for (int _fi = 0; _fi < n; _fi++) if (ev[_fi].data_buffer) bp_free_buffer(&f.server, ev[_fi].data_buffer);
    assert(n == 1);
    assert(ev[0].cmd == bp_br_transaction(abi));
    assert(ev[0].code == 0x1234U);
    assert(ev[0].flags == 0U);
    /* Forged wire sender fields are ignored; trusted fixture identity wins. */
    assert(ev[0].sender_pid == 101U);
    assert(ev[0].sender_euid == 1101U);
    assert(ev[0].payload_size == sizeof(payload));
    assert(memcmp(ev[0].payload, payload, sizeof(payload)) == 0);

    uint8_t reply[] = { 0x99, 0x88, 0x77, 0x66, 0x55 };
    rc = bp_ctx_reply(&f.server, 0x4321U, reply, sizeof(reply), 512, &bwr);
    assert(rc == 0);
    assert(bwr.write_consumed == 4U + bp_txn_size(abi));
    assert(bwr.read_consumed == 4U);
    n = bp_parse_events(&f.server, (uint32_t)bwr.read_consumed,
                        ev, BP_MAX_EVENTS);
    if (n > 0) for (int _fi = 0; _fi < n; _fi++) if (ev[_fi].data_buffer) bp_free_buffer(&f.server, ev[_fi].data_buffer);
    assert(n == 1);
    assert(ev[0].cmd == ANDROID_BINDER_BR_TRANSACTION_COMPLETE);

    rc = bp_ctx_read(&f.client, 512, &bwr);
    assert(rc == 0);
    assert(bwr.read_consumed == 4U + bp_txn_size(abi) + 8U);
    n = bp_parse_events(&f.client, (uint32_t)bwr.read_consumed,
                        ev, BP_MAX_EVENTS);
    if (n > 0) for (int _fi = 0; _fi < n; _fi++) if (ev[_fi].data_buffer) bp_free_buffer(&f.client, ev[_fi].data_buffer);
    assert(n == 1);
    assert(ev[0].cmd == bp_br_reply(abi));
    assert(ev[0].code == 0x4321U);
    assert(ev[0].sender_pid == 50U);
    assert(ev[0].sender_euid == 1000U);
    assert(ev[0].payload_size == sizeof(reply));
    assert(memcmp(ev[0].payload, reply, sizeof(reply)) == 0);

    /* One-way transaction is delivered with TF_ONE_WAY and no reply stack. */
    uint8_t async_payload[] = { 0x41, 0x42 };
    rc = bp_ctx_send(&f.client, 1, 0x55U,
                     ANDROID_BINDER_TRANSACTION_TF_ONE_WAY,
                     async_payload, sizeof(async_payload), 512, &bwr);
    assert(rc == 0);
    rc = bp_ctx_read(&f.server, 512, &bwr);
    assert(rc == 0);
    n = bp_parse_events(&f.server, (uint32_t)bwr.read_consumed,
                        ev, BP_MAX_EVENTS);
    if (n > 0) for (int _fi = 0; _fi < n; _fi++) if (ev[_fi].data_buffer) bp_free_buffer(&f.server, ev[_fi].data_buffer);
    assert(n == 1);
    assert(ev[0].cmd == bp_br_transaction(abi));
    assert(ev[0].code == 0x55U);
    assert(ev[0].flags == ANDROID_BINDER_TRANSACTION_TF_ONE_WAY);
    assert(ev[0].payload_size == sizeof(async_payload));
    assert(memcmp(ev[0].payload, async_payload, sizeof(async_payload)) == 0);

    android_binder_diagnostics_t core_diag;
    android_binder_get_diagnostics(&core_diag);
    assert(core_diag.transactions_accepted == 2U);
    assert(core_diag.replies_accepted == 1U);
    assert(core_diag.queue_depth_tx == 0U);
    assert(core_diag.queue_depth_reply == 0U);
}

static void test_valid_transactions_and_replies(void) {
    printf("  Testing valid serialized transactions and replies on both ABIs...\n");
    run_roundtrip_for_abi(ANDROID_BINDER_ABI_X86_64);
    run_roundtrip_for_abi(ANDROID_BINDER_ABI_ARM64);
    run_roundtrip_for_abi(ANDROID_BINDER_ABI_RISCV64);
    run_roundtrip_for_abi(ANDROID_BINDER_ABI_ARM32);
    run_roundtrip_for_abi(ANDROID_BINDER_ABI_RISCV32);
}

static void test_access_domain_and_stale_handles(void) {
    printf("  Testing unauthorized access, domain isolation and stale handles...\n");

    reset_all();
    bp_user_t cu, su;
    bp_user_init(&cu, 0x100000000ULL);
    bp_user_init(&su, 0x200000000ULL);
    android_binder_handle_t h = register_service(610, 0, 50,
                                                 ANDROID_SEC_SID_SYSTEM_SERVER);
    bp_ctx_t server;
    assert(bp_ctx_init(&server, &su, ANDROID_BINDER_ABI_X86_64,
                       ANDROID_BINDER_DOMAIN_BINDER, 50, 1000,
                       ANDROID_SEC_SID_SYSTEM_SERVER, 0) == 0);
    assert(android_binder_protocol_set_service(&server.proto, &h) == 0);

    bp_ctx_t iso;
    assert(bp_ctx_init(&iso, &cu, ANDROID_BINDER_ABI_X86_64,
                       ANDROID_BINDER_DOMAIN_BINDER, 102, 1002,
                       ANDROID_SEC_SID_ISOLATED_APP, 0) == 0);
    assert(android_binder_protocol_bind_handle(&iso.proto, 1, &h) == 0);
    bp_bwr_t bwr;
    assert(bp_ctx_send(&iso, 1, 0x10U, 0U, NULL, 0U, 512, &bwr) ==
           ANDROID_BINDER_PROTO_ERR_ACCESS_DENIED);
    android_binder_diagnostics_t core_diag;
    android_binder_get_diagnostics(&core_diag);
    assert(core_diag.queue_depth_tx == 0U);
    android_binder_protocol_diagnostics_t iso_diag;
    android_binder_get_protocol_diagnostics(&iso.proto, &iso_diag);
    assert(iso_diag.access_denied_rejections >= 1U);

    /* A different device domain cannot bind or reach the same service. */
    bp_ctx_t hw;
    assert(bp_ctx_init(&hw, &cu, ANDROID_BINDER_ABI_X86_64,
                       ANDROID_BINDER_DOMAIN_HWBINDER, 103, 1003,
                       ANDROID_SEC_SID_APP, 0) == 0);
    assert(android_binder_protocol_bind_handle(&hw.proto, 1, &h) ==
           ANDROID_BINDER_PROTO_ERR_DOMAIN);
    /* Handle zero without a registered context manager fails closed. */
    assert(bp_ctx_send(&hw, 0, 0x11U, 0U, NULL, 0U, 512, &bwr) ==
           ANDROID_BINDER_PROTO_ERR_BAD_HANDLE);
    android_binder_protocol_diagnostics_t hw_diag;
    android_binder_get_protocol_diagnostics(&hw.proto, &hw_diag);
    assert(hw_diag.domain_rejections >= 1U);
    assert(hw_diag.bad_handle_rejections >= 1U);

    /* Stale handle after destroy, then after re-registration. */
    reset_all();
    bp_user_init(&cu, 0x100000000ULL);
    bp_user_init(&su, 0x200000000ULL);
    android_binder_handle_t old_h = register_service(620, 0, 60,
                                                     ANDROID_SEC_SID_SYSTEM_SERVER);
    bp_ctx_t client;
    assert(bp_ctx_init(&client, &cu, ANDROID_BINDER_ABI_X86_64,
                       ANDROID_BINDER_DOMAIN_BINDER, 104, 1004,
                       ANDROID_SEC_SID_APP, 0) == 0);
    assert(android_binder_protocol_bind_handle(&client.proto, 7, &old_h) == 0);
    assert(android_binder_node_destroy(620) == 0);
    android_binder_protocol_notify_service_destroyed(620);
    assert(bp_ctx_send(&client, 7, 0x20U, 0U, NULL, 0U, 512, &bwr) ==
           ANDROID_BINDER_PROTO_ERR_BAD_HANDLE);

    android_binder_handle_t new_h = register_service(620, 0, 60,
                                                     ANDROID_SEC_SID_SYSTEM_SERVER);
    assert(new_h.generation > old_h.generation);
    assert(bp_ctx_send(&client, 7, 0x20U, 0U, NULL, 0U, 512, &bwr) ==
           ANDROID_BINDER_PROTO_ERR_STALE_HANDLE);

    assert(android_binder_protocol_bind_handle(&client.proto, 8, &new_h) == 0);
    assert(bp_ctx_send(&client, 8, 0x20U, 0U, NULL, 0U, 512, &bwr) == 0);

    android_binder_protocol_diagnostics_t diag;
    android_binder_get_protocol_diagnostics(&client.proto, &diag);
    assert(diag.stale_handle_rejections >= 1U);
    assert(diag.bad_handle_rejections >= 1U);
}

static void test_malformed_and_overflow(void) {
    printf("  Testing invalid encodings, truncation, overflow and malformed input...\n");

    fixture_t f;
    setup_fixture(&f, ANDROID_BINDER_ABI_X86_64, 630);
    bp_bwr_t bwr;
    uint8_t payload[4] = { 1, 2, 3, 4 };

    /* Truncated command stream: partial header and partial transaction. */
    uint8_t tiny[2] = { 0x42, 0x42 };
    assert(raw_write(&f.client, tiny, sizeof(tiny), 0, &bwr) ==
           ANDROID_BINDER_PROTO_ERR_TRUNCATED);

    bp_writer_t w;
    bp_writer_init(&w, &f.cu, f.client.abi);
    assert(bp_writer_add_txn(&w, 0, 1U, 0x1234U, 0U, 0U, 0U,
                             payload, sizeof(payload)) == 0);
    assert(raw_write(&f.client, w.buf, 12U, 0, &bwr) ==
           ANDROID_BINDER_PROTO_ERR_TRUNCATED);
    uint32_t full_len = w.len;

    /* Invalid BC command encoding (wrong ABI width) and unknown command. */
    uint8_t bad_cmd[4];
    bp_put32(bad_cmd, ANDROID_BINDER_BC_TRANSACTION_32);
    assert(raw_write(&f.client, bad_cmd, sizeof(bad_cmd), 0, &bwr) ==
           ANDROID_BINDER_PROTO_ERR_BAD_COMMAND);
    bp_put32(bad_cmd, 0x12345678U);
    assert(raw_write(&f.client, bad_cmd, sizeof(bad_cmd), 0, &bwr) ==
           ANDROID_BINDER_PROTO_ERR_BAD_COMMAND);

    /* Known but unsupported BC command fails explicitly. */
    uint8_t unsupported[4];
    bp_put32(unsupported, 0x40046302U); /* BC_ACQUIRE_RESULT */
    assert(raw_write(&f.client, unsupported, sizeof(unsupported), 0, &bwr) ==
           ANDROID_BINDER_PROTO_ERR_UNSUPPORTED);
    bp_put32(unsupported, 0x40086303U); /* BC_FREE_BUFFER on 64-bit */
    assert(raw_write(&f.client, unsupported, sizeof(unsupported), 0, &bwr) ==
           ANDROID_BINDER_PROTO_ERR_TRUNCATED);

    /* Payload size limit and pointer overflow. */
    bp_writer_t bad = w;
    patch_u64(bad.abi, bad.buf + 4U, off_data_size(bad.abi),
              ANDROID_BINDER_INLINE_PAYLOAD_MAX + 1U);
    assert(raw_write(&f.client, bad.buf, full_len, 0, &bwr) ==
           ANDROID_BINDER_PROTO_ERR_PAYLOAD_LIMIT);

    bad = w;
    patch_u64(bad.abi, bad.buf + 4U, off_data_size(bad.abi), 4U);
    patch_u64(bad.abi, bad.buf + 4U, off_data_buffer(bad.abi),
              UINT64_MAX - 2U);
    assert(raw_write(&f.client, bad.buf, full_len, 0, &bwr) ==
           ANDROID_BINDER_PROTO_ERR_OVERFLOW);

    bad = w;
    patch_u64(bad.abi, bad.buf + 4U, off_data_size(bad.abi), 1U);
    patch_u64(bad.abi, bad.buf + 4U, off_data_buffer(bad.abi), 0U);
    assert(raw_write(&f.client, bad.buf, full_len, 0, &bwr) ==
           ANDROID_BINDER_PROTO_ERR_MALFORMED);

    /* Non-zero unsupported offsets are rejected with arithmetic checks. */
    bad = w;
    patch_u64(bad.abi, bad.buf + 4U, off_offsets_size(bad.abi), 8U);
    patch_u64(bad.abi, bad.buf + 4U, off_data_offsets(bad.abi),
              f.cu.base + BP_WRITE_OFF);
    assert(raw_write(&f.client, bad.buf, full_len, 0, &bwr) ==
           ANDROID_BINDER_PROTO_ERR_MALFORMED);

    bad = w;
    patch_u64(bad.abi, bad.buf + 4U, off_offsets_size(bad.abi), 7U);
    patch_u64(bad.abi, bad.buf + 4U, off_data_offsets(bad.abi),
              f.cu.base + BP_WRITE_OFF);
    assert(raw_write(&f.client, bad.buf, full_len, 0, &bwr) ==
           ANDROID_BINDER_PROTO_ERR_MALFORMED);

    bad = w;
    patch_u64(bad.abi, bad.buf + 4U, off_offsets_size(bad.abi), 8U);
    patch_u64(bad.abi, bad.buf + 4U, off_data_offsets(bad.abi),
              UINT64_MAX - 3U);
    assert(raw_write(&f.client, bad.buf, full_len, 0, &bwr) ==
           ANDROID_BINDER_PROTO_ERR_OVERFLOW);

    /* Unsupported transaction flags. */
    bad = w;
    patch_u64(bad.abi, bad.buf + 4U, off_flags(bad.abi), 0x10U);
    assert(raw_write(&f.client, bad.buf, full_len, 0, &bwr) ==
           ANDROID_BINDER_PROTO_ERR_UNSUPPORTED);

    /* Out-of-range payload pointer fails during user copy, not by dereference. */
    bad = w;
    patch_u64(bad.abi, bad.buf + 4U, off_data_buffer(bad.abi),
              f.cu.base + BP_ARENA_SIZE - 1U);
    patch_u64(bad.abi, bad.buf + 4U, off_data_size(bad.abi), 4U);
    assert(raw_write(&f.client, bad.buf, full_len, 0, &bwr) ==
           ANDROID_BINDER_PROTO_ERR_FAULT);

    /* Write/read pointer and buffer-size validation. */
    reset_all();
    bp_user_t u;
    bp_user_init(&u, 0x10000000ULL);
    bp_ctx_t c32;
    assert(bp_ctx_init(&c32, &u, ANDROID_BINDER_ABI_ARM32,
                       ANDROID_BINDER_DOMAIN_BINDER, 12, 1002,
                       ANDROID_SEC_SID_APP, 0) == 0);
    bp_put32(u.mem + BP_BWR_OFF + 0, 16U);          /* write_size */
    bp_put32(u.mem + BP_BWR_OFF + 8, 0xfffffff0U);  /* write_buffer overflow */
    assert(android_binder_protocol_ioctl(&c32.proto,
                                         ANDROID_BINDER_CMD_WRITE_READ_32,
                                         u.base + BP_BWR_OFF) ==
           ANDROID_BINDER_PROTO_ERR_OVERFLOW);
    bp_put32(u.mem + BP_BWR_OFF + 0, 0U);
    bp_put32(u.mem + BP_BWR_OFF + 12, 8U);          /* read_size */
    bp_put32(u.mem + BP_BWR_OFF + 20, 0U);          /* read_buffer NULL */
    assert(android_binder_protocol_ioctl(&c32.proto,
                                         ANDROID_BINDER_CMD_WRITE_READ_32,
                                         u.base + BP_BWR_OFF) ==
           ANDROID_BINDER_PROTO_ERR_MALFORMED);
    bp_put32(u.mem + BP_BWR_OFF + 12, 0U);
    bp_put32(u.mem + BP_BWR_OFF + 0, ANDROID_BINDER_PROTO_MAX_BUFFER + 1U);
    bp_put32(u.mem + BP_BWR_OFF + 8, (uint32_t)(u.base + BP_WRITE_OFF));
    assert(android_binder_protocol_ioctl(&c32.proto,
                                         ANDROID_BINDER_CMD_WRITE_READ_32,
                                         u.base + BP_BWR_OFF) ==
           ANDROID_BINDER_PROTO_ERR_LIMIT);
    assert(android_binder_protocol_ioctl(&c32.proto,
                                         ANDROID_BINDER_CMD_WRITE_READ_32,
                                         0) ==
           ANDROID_BINDER_PROTO_ERR_MALFORMED);
    assert(android_binder_protocol_ioctl(&c32.proto,
                                         ANDROID_BINDER_CMD_WRITE_READ_32,
                                         UINT64_MAX - 8U) ==
           ANDROID_BINDER_PROTO_ERR_OVERFLOW);

    android_binder_diagnostics_t core_diag;
    android_binder_get_diagnostics(&core_diag);
    assert(core_diag.queue_depth_tx == 0U);
    assert(core_diag.queue_depth_reply == 0U);
}

static void test_output_capacity_and_copy_failures(void) {
    printf("  Testing output capacity, partial copy failure and recovery...\n");

    fixture_t f;
    setup_fixture(&f, ANDROID_BINDER_ABI_X86_64, 640);
    uint8_t payload[16];
    for (size_t i = 0; i < sizeof(payload); i++) {
        payload[i] = (uint8_t)(0x30U + i);
    }
    bp_bwr_t bwr;
    assert(bp_ctx_send(&f.client, 1, 0x101U, 0U,
                       payload, sizeof(payload), 512, &bwr) == 0);

    /* Wrong-size output buffer gives explicit backpressure; tx is not lost. */
    assert(bp_ctx_read(&f.server, 8, &bwr) ==
           ANDROID_BINDER_PROTO_ERR_OUTPUT_FULL);
    assert(bwr.read_consumed == 0U);
    android_binder_diagnostics_t core_diag;
    android_binder_get_diagnostics(&core_diag);
    assert(core_diag.queue_depth_tx == 1U);

    /* A partial read-buffer copy fails, and the pending tx stays recoverable. */
    f.su.fail_to_call = f.su.to_calls + 1;
    f.su.partial_to_fail = 1;
    assert(bp_ctx_read(&f.server, 512, &bwr) ==
           ANDROID_BINDER_PROTO_ERR_FAULT);
    assert(bwr.read_consumed == 0U);
    android_binder_get_diagnostics(&core_diag);
    assert(core_diag.queue_depth_tx == 1U);
    f.su.fail_to_call = -1;
    f.su.partial_to_fail = 0;

    assert(bp_ctx_read(&f.server, 512, &bwr) == 0);
    bp_event_t ev[BP_MAX_EVENTS];
    int n = bp_parse_events(&f.server, (uint32_t)bwr.read_consumed,
                            ev, BP_MAX_EVENTS);
    if (n > 0) for (int _fi = 0; _fi < n; _fi++) if (ev[_fi].data_buffer) bp_free_buffer(&f.server, ev[_fi].data_buffer);
    assert(n == 1);
    assert(ev[0].cmd == bp_br_transaction(f.server.abi));
    assert(ev[0].code == 0x101U);
    assert(ev[0].payload_size == sizeof(payload));
    assert(memcmp(ev[0].payload, payload, sizeof(payload)) == 0);

    /* Reply to keep pending-call state clear before the next failure. */
    assert(bp_ctx_reply(&f.server, 0x102U, payload, 4U, 512, &bwr) == 0);
    assert(bp_ctx_read(&f.client, 512, &bwr) == 0);

    /* Payload copy-in failure rejects the command without changing the queue. */
    f.cu.fail_from_call = f.cu.from_calls + 3; /* bwr, write buffer, payload */
    assert(bp_ctx_send(&f.client, 1, 0x103U, 0U,
                       payload, sizeof(payload), 0, &bwr) ==
           ANDROID_BINDER_PROTO_ERR_FAULT);
    android_binder_get_diagnostics(&core_diag);
    assert(core_diag.queue_depth_tx == 0U);
    f.cu.fail_from_call = -1;

    assert(bp_ctx_send(&f.client, 1, 0x103U, 0U,
                       payload, sizeof(payload), 512, &bwr) == 0);
    assert(bp_ctx_read(&f.server, 512, &bwr) == 0);
    n = bp_parse_events(&f.server, (uint32_t)bwr.read_consumed,
                        ev, BP_MAX_EVENTS);
    if (n > 0) for (int _fi = 0; _fi < n; _fi++) if (ev[_fi].data_buffer) bp_free_buffer(&f.server, ev[_fi].data_buffer);
    assert(n == 1);
    assert(ev[0].code == 0x103U);

    android_binder_protocol_diagnostics_t pdiag;
    android_binder_get_protocol_diagnostics(&f.server.proto, &pdiag);
    assert(pdiag.fault_rejections >= 1U);
    assert(pdiag.output_full_rejections >= 1U);
}

static void test_queue_exhaustion_and_recovery(void) {
    printf("  Testing queue exhaustion and recovery through the protocol...\n");

    fixture_t f;
    setup_fixture(&f, ANDROID_BINDER_ABI_X86_64, 650);
    bp_bwr_t bwr;
    uint8_t payload[2] = { 0xAA, 0xBB };

    for (uint32_t i = 0; i < ANDROID_BINDER_QUEUE_CAPACITY; i++) {
        assert(bp_ctx_send(&f.client, 1, 0x200U + i,
                           ANDROID_BINDER_TRANSACTION_TF_ONE_WAY,
                           payload, sizeof(payload), 0, &bwr) == 0);
    }
    assert(bp_ctx_send(&f.client, 1, 0x999U,
                       ANDROID_BINDER_TRANSACTION_TF_ONE_WAY,
                       payload, sizeof(payload), 0, &bwr) ==
           ANDROID_BINDER_PROTO_ERR_QUEUE_FULL);

    android_binder_diagnostics_t core_diag;
    android_binder_get_diagnostics(&core_diag);
    assert(core_diag.queue_depth_tx == ANDROID_BINDER_QUEUE_CAPACITY);

    for (uint32_t i = 0; i < ANDROID_BINDER_QUEUE_CAPACITY; i++) {
        assert(bp_ctx_read(&f.server, 512, &bwr) == 0);
        bp_event_t qev[BP_MAX_EVENTS];
        int qn = bp_parse_events(&f.server, (uint32_t)bwr.read_consumed,
                                 qev, BP_MAX_EVENTS);
        if (qn > 0) for (int _fi = 0; _fi < qn; _fi++)
            if (qev[_fi].data_buffer)
                bp_free_buffer(&f.server, qev[_fi].data_buffer);
        assert(qn == 1);
    }
    android_binder_get_diagnostics(&core_diag);
    assert(core_diag.queue_depth_tx == 0U);

    /* Queue accepts work again after the server drains it. */
    assert(bp_ctx_send(&f.client, 1, 0xAAA0U,
                       ANDROID_BINDER_TRANSACTION_TF_ONE_WAY,
                       payload, sizeof(payload), 512, &bwr) == 0);
    assert(bwr.write_consumed == 4U + bp_txn_size(f.client.abi));
    assert(bwr.read_consumed > 0U); /* pending completions emitted */
    assert(bp_ctx_read(&f.server, 512, &bwr) == 0);
    bp_event_t qev[BP_MAX_EVENTS];
    int qn = bp_parse_events(&f.server, (uint32_t)bwr.read_consumed, qev,
                             BP_MAX_EVENTS);
    if (qn > 0) for (int _fi = 0; _fi < qn; _fi++)
        if (qev[_fi].data_buffer)
            bp_free_buffer(&f.server, qev[_fi].data_buffer);

    android_binder_protocol_diagnostics_t pdiag;
    android_binder_get_protocol_diagnostics(&f.client.proto, &pdiag);
    assert(pdiag.queue_full_rejections >= 1U);
}

static void test_two_client_isolation(void) {
    printf("  Testing two independent clients and reply isolation...\n");

    reset_all();
    bp_user_t u1, u2, us;
    bp_user_init(&u1, 0x100000000ULL);
    bp_user_init(&u2, 0x200000000ULL);
    bp_user_init(&us, 0x300000000ULL);
    android_binder_handle_t h = register_service(700, 0, 200,
                                                 ANDROID_SEC_SID_SYSTEM_SERVER);
    bp_ctx_t server, c1, c2;
    assert(bp_ctx_init(&server, &us, ANDROID_BINDER_ABI_X86_64,
                       ANDROID_BINDER_DOMAIN_BINDER, 200, 2000,
                       ANDROID_SEC_SID_SYSTEM_SERVER, 0) == 0);
    assert(android_binder_protocol_set_service(&server.proto, &h) == 0);
    assert(bp_ctx_init(&c1, &u1, ANDROID_BINDER_ABI_X86_64,
                       ANDROID_BINDER_DOMAIN_BINDER, 201, 2001,
                       ANDROID_SEC_SID_APP, 0) == 0);
    assert(bp_ctx_init(&c2, &u2, ANDROID_BINDER_ABI_X86_64,
                       ANDROID_BINDER_DOMAIN_BINDER, 202, 2002,
                       ANDROID_SEC_SID_APP, 0) == 0);
    assert(android_binder_protocol_bind_handle(&c1.proto, 1, &h) == 0);
    assert(android_binder_protocol_bind_handle(&c2.proto, 1, &h) == 0);

    uint8_t p1[] = { 0xC1, 0xC1 };
    uint8_t p2[] = { 0xC2, 0xC2, 0xC2 };
    bp_bwr_t bwr;
    assert(bp_ctx_send(&c1, 1, 0x111U, 0U, p1, sizeof(p1), 512, &bwr) == 0);
    assert(bp_ctx_send(&c2, 1, 0x222U, 0U, p2, sizeof(p2), 512, &bwr) == 0);

    bp_event_t ev[BP_MAX_EVENTS];
    uint8_t r1[] = { 0xD1 };
    uint8_t r2[] = { 0xD2, 0xD2 };

    /* Server reads and replies to each client independently. */
    assert(bp_ctx_read(&server, 512, &bwr) == 0);
    int n = bp_parse_events(&server, (uint32_t)bwr.read_consumed,
                            ev, BP_MAX_EVENTS);
    if (n > 0) for (int _fi = 0; _fi < n; _fi++) if (ev[_fi].data_buffer) bp_free_buffer(&server, ev[_fi].data_buffer);
    assert(n == 1);
    assert(ev[0].code == 0x111U);
    assert(ev[0].sender_pid == 201U);
    assert(ev[0].payload_size == sizeof(p1));
    assert(bp_ctx_reply(&server, 0x911U, r1, sizeof(r1), 0, &bwr) == 0);

    /* Next server read returns reply completion plus client-2's transaction. */
    assert(bp_ctx_read(&server, 512, &bwr) == 0);
    n = bp_parse_events(&server, (uint32_t)bwr.read_consumed,
                        ev, BP_MAX_EVENTS);
    if (n > 0) for (int _fi = 0; _fi < n; _fi++) if (ev[_fi].data_buffer) bp_free_buffer(&server, ev[_fi].data_buffer);
    assert(n == 2);
    assert(ev[0].cmd == ANDROID_BINDER_BR_TRANSACTION_COMPLETE);
    assert(ev[1].cmd == bp_br_transaction(server.abi));
    assert(ev[1].code == 0x222U);
    assert(ev[1].sender_pid == 202U);
    assert(ev[1].payload_size == sizeof(p2));
    assert(memcmp(ev[1].payload, p2, sizeof(p2)) == 0);
    assert(bp_ctx_reply(&server, 0x922U, r2, sizeof(r2), 0, &bwr) == 0);

    /* Each client receives only its own reply. */
    assert(bp_ctx_read(&c1, 512, &bwr) == 0);
    n = bp_parse_events(&c1, (uint32_t)bwr.read_consumed,
                        ev, BP_MAX_EVENTS);
    if (n > 0) for (int _fi = 0; _fi < n; _fi++) if (ev[_fi].data_buffer) bp_free_buffer(&c1, ev[_fi].data_buffer);
    assert(n == 1);
    assert(ev[0].cmd == bp_br_reply(c1.abi));
    assert(ev[0].code == 0x911U);
    assert(ev[0].payload_size == sizeof(r1));
    assert(memcmp(ev[0].payload, r1, sizeof(r1)) == 0);

    assert(bp_ctx_read(&c2, 512, &bwr) == 0);
    n = bp_parse_events(&c2, (uint32_t)bwr.read_consumed,
                        ev, BP_MAX_EVENTS);
    if (n > 0) for (int _fi = 0; _fi < n; _fi++) if (ev[_fi].data_buffer) bp_free_buffer(&c2, ev[_fi].data_buffer);
    assert(n == 1);
    assert(ev[0].cmd == bp_br_reply(c2.abi));
    assert(ev[0].code == 0x922U);
    assert(ev[0].payload_size == sizeof(r2));
    assert(memcmp(ev[0].payload, r2, sizeof(r2)) == 0);

    /* No cross-talk remains queued. */
    assert(bp_ctx_read(&c1, 512, &bwr) == 0);
    assert(bwr.read_consumed == 0U);
    assert(bp_ctx_read(&c2, 512, &bwr) == 0);
    assert(bwr.read_consumed == 0U);
}

static void test_repeated_cycles_and_performance(void) {
    printf("  Testing 10,000 repeated serialized transaction/reply cycles...\n");

    fixture_t f;
    setup_fixture(&f, ANDROID_BINDER_ABI_X86_64, 660);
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
        uint32_t code = 0x1000U + (i & 0xfffU);
        int rc = bp_ctx_send(&f.client, 1, code, 0U,
                             payload, sizeof(payload), 512, &bwr);
        assert(rc == 0);
        int n = bp_parse_events(&f.client, (uint32_t)bwr.read_consumed,
                                ev, BP_MAX_EVENTS);
    if (n > 0) for (int _fi = 0; _fi < n; _fi++) if (ev[_fi].data_buffer) bp_free_buffer(&f.client, ev[_fi].data_buffer);
        assert(n == 1);
        assert(ev[0].cmd == ANDROID_BINDER_BR_TRANSACTION_COMPLETE);

        assert(bp_ctx_read(&f.server, 512, &bwr) == 0);
        n = bp_parse_events(&f.server, (uint32_t)bwr.read_consumed,
                            ev, BP_MAX_EVENTS);
    if (n > 0) for (int _fi = 0; _fi < n; _fi++) if (ev[_fi].data_buffer) bp_free_buffer(&f.server, ev[_fi].data_buffer);
        assert(n == 1);
        assert(ev[0].cmd == bp_br_transaction(f.server.abi));
        assert(ev[0].code == code);
        assert(ev[0].payload_size == sizeof(payload));
        assert(memcmp(ev[0].payload, payload, sizeof(payload)) == 0);

        assert(bp_ctx_reply(&f.server, code ^ 0xFFFFU, reply, sizeof(reply),
                            512, &bwr) == 0);
        n = bp_parse_events(&f.server, (uint32_t)bwr.read_consumed,
                            ev, BP_MAX_EVENTS);
    if (n > 0) for (int _fi = 0; _fi < n; _fi++) if (ev[_fi].data_buffer) bp_free_buffer(&f.server, ev[_fi].data_buffer);
        assert(n == 1);
        assert(ev[0].cmd == ANDROID_BINDER_BR_TRANSACTION_COMPLETE);

        assert(bp_ctx_read(&f.client, 512, &bwr) == 0);
        n = bp_parse_events(&f.client, (uint32_t)bwr.read_consumed,
                            ev, BP_MAX_EVENTS);
    if (n > 0) for (int _fi = 0; _fi < n; _fi++) if (ev[_fi].data_buffer) bp_free_buffer(&f.client, ev[_fi].data_buffer);
        assert(n == 1);
        assert(ev[0].cmd == bp_br_reply(f.client.abi));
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
    double ns_per_cycle = (double)elapsed_ns / (double)cycles;
    double cycles_per_sec = 1e9 / ns_per_cycle;
    printf("    cycles=%u elapsed_ns=%llu ns_per_cycle=%.1f cycles_per_sec=%.0f\n",
           cycles, (unsigned long long)elapsed_ns, ns_per_cycle, cycles_per_sec);

    android_binder_protocol_diagnostics_t pdiag;
    android_binder_get_protocol_diagnostics(&f.client.proto, &pdiag);
    assert(pdiag.transactions_sent == cycles);
    assert(pdiag.completions_emitted >= cycles);
    assert(pdiag.pending_replies == 0U);
    android_binder_get_protocol_diagnostics(&f.server.proto, &pdiag);
    assert(pdiag.replies_sent == cycles);
    assert(pdiag.transactions_delivered == cycles);
    assert(pdiag.reply_stack_depth == 0U);
    assert(pdiag.pending_completions == 0U);

    android_binder_diagnostics_t core_diag;
    android_binder_get_diagnostics(&core_diag);
    assert(core_diag.queue_depth_tx == 0U);
    assert(core_diag.queue_depth_reply == 0U);
}

static void test_static_memory_report(void) {
    printf("  Static protocol state bytes: %u\n",
           android_binder_protocol_static_state_bytes());
    printf("  Context bytes: %zu, max command buffer bytes: %u\n",
           sizeof(android_binder_protocol_t),
           (unsigned)ANDROID_BINDER_PROTO_MAX_BUFFER);
    assert(android_binder_protocol_static_state_bytes() > 0U);
}

int main(void) {
    printf("Running test_android_binder_protocol (Binder IOCTL protocol suite)...\n");

    test_abi_layouts_and_version();
    test_ioctl_controls_and_security();
    test_valid_transactions_and_replies();
    test_access_domain_and_stale_handles();
    test_malformed_and_overflow();
    test_output_capacity_and_copy_failures();
    test_queue_exhaustion_and_recovery();
    test_two_client_isolation();
    test_repeated_cycles_and_performance();
    test_static_memory_report();

    printf("test_android_binder_protocol passed!\n");
    return 0;
}
