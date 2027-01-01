#include <stdio.h>
#include <string.h>
#include <assert.h>
#include "binder_protocol_host_support.h"

/* Mock for bh_translation_event_record in host demo environments */
void bh_translation_event_record(int event) {
    (void)event;
}

static bp_event_t g_events[BP_MAX_EVENTS];

static int demo_read_events(bp_ctx_t* c, bp_bwr_t* bwr, uint32_t expected) {
    int n = bp_parse_events(c, (uint32_t)bwr->read_consumed,
                            g_events, BP_MAX_EVENTS);
    if (n > 0) {
        for (int i = 0; i < n; i++) {
            if (g_events[i].data_buffer) {
                (void)bp_free_buffer(c, g_events[i].data_buffer);
            }
        }
    }
    if (n != (int)expected) {
        printf("    event parse mismatch: pid=%u has_service=%d got=%d expected=%u read_consumed=%llu\n",
               c->proto.caller_pid, c->proto.has_service,
               n, expected, (unsigned long long)bwr->read_consumed);
        for (int i = 0; i < n; i++) {
            printf("      ev[%d] cmd=0x%x code=0x%x payload=%u\n",
                   i, g_events[i].cmd, g_events[i].code,
                   g_events[i].payload_size);
        }
    }
    assert(n == (int)expected);
    return n;
}

int main(void) {
    printf("Running demo_android_binder_protocol (isolated host demonstration)...\n");

    /* Host fixture identities are test metadata, not authenticated authority. */
    android_binder_dist_reset();
    android_binder_protocol_reset();

    bp_user_t u1, u2, us;
    bp_user_init(&u1, 0x100000000ULL);
    bp_user_init(&u2, 0x200000000ULL);
    bp_user_init(&us, 0x300000000ULL);

    /* 1-2. Trusted adapter registers the service and sets up two clients. */
    android_binder_handle_t service;
    memset(&service, 0, sizeof(service));
    assert(android_binder_node_register(700, 0, 200,
                                        ANDROID_SEC_SID_SYSTEM_SERVER,
                                        &service) == 0);

    bp_ctx_t server, c1, c2;
    assert(bp_ctx_init(&server, &us, ANDROID_BINDER_ABI_X86_64,
                       ANDROID_BINDER_DOMAIN_BINDER, 200, 2000,
                       ANDROID_SEC_SID_SYSTEM_SERVER, 0) == 0);
    assert(android_binder_protocol_set_service(&server.proto, &service) == 0);
    assert(bp_ctx_init(&c1, &u1, ANDROID_BINDER_ABI_X86_64,
                       ANDROID_BINDER_DOMAIN_BINDER, 101, 1101,
                       ANDROID_SEC_SID_APP, 0) == 0);
    assert(bp_ctx_init(&c2, &u2, ANDROID_BINDER_ABI_X86_64,
                       ANDROID_BINDER_DOMAIN_BINDER, 102, 1002,
                       ANDROID_SEC_SID_APP, 0) == 0);
    assert(android_binder_protocol_bind_handle(&c1.proto, 1, &service) == 0);
    assert(android_binder_protocol_bind_handle(&c2.proto, 1, &service) == 0);
    printf("  [1-2] clients registered; service 700 registered on core 0\n");

    /* 3-6. Serialized transaction and reply round-trip for two clients. */
    const char* p1 = "from-client-1";
    const char* p2 = "from-client-2";
    bp_bwr_t bwr;
    assert(bp_ctx_send(&c1, 1, 0x111U, 0U, p1, (uint32_t)strlen(p1),
                       256, &bwr) == 0);
    assert(demo_read_events(&c1, &bwr, 1) == 1);
    assert(g_events[0].cmd == ANDROID_BINDER_BR_TRANSACTION_COMPLETE);
    assert(bp_ctx_send(&c2, 1, 0x222U, 0U, p2, (uint32_t)strlen(p2),
                       256, &bwr) == 0);
    assert(demo_read_events(&c2, &bwr, 1) == 1);

    assert(bp_ctx_read(&server, 512, &bwr) == 0);
    assert(demo_read_events(&server, &bwr, 1) == 1);
    assert(g_events[0].cmd == ANDROID_BINDER_BR_TRANSACTION_64);
    assert(g_events[0].code == 0x111U);
    assert(g_events[0].sender_pid == 101U);
    assert(g_events[0].payload_size == strlen(p1));
    assert(memcmp(g_events[0].payload, p1, strlen(p1)) == 0);

    const char* r1 = "reply-1";
    assert(bp_ctx_reply(&server, 0x911U, r1, (uint32_t)strlen(r1),
                        0, &bwr) == 0);

    /* Next server read returns the reply completion and client-2's transaction. */
    assert(bp_ctx_read(&server, 512, &bwr) == 0);
    assert(demo_read_events(&server, &bwr, 2) == 2);
    assert(g_events[0].cmd == ANDROID_BINDER_BR_TRANSACTION_COMPLETE);
    assert(g_events[1].cmd == ANDROID_BINDER_BR_TRANSACTION_64);
    assert(g_events[1].code == 0x222U);
    assert(g_events[1].sender_pid == 102U);
    assert(g_events[1].payload_size == strlen(p2));
    assert(memcmp(g_events[1].payload, p2, strlen(p2)) == 0);

    const char* r2 = "reply-2";
    assert(bp_ctx_reply(&server, 0x922U, r2, (uint32_t)strlen(r2),
                        0, &bwr) == 0);

    assert(bp_ctx_read(&c1, 512, &bwr) == 0);
    assert(demo_read_events(&c1, &bwr, 1) == 1);
    assert(g_events[0].cmd == ANDROID_BINDER_BR_REPLY_64);
    assert(g_events[0].code == 0x911U);
    assert(g_events[0].payload_size == strlen(r1));
    assert(memcmp(g_events[0].payload, r1, strlen(r1)) == 0);

    assert(bp_ctx_read(&c2, 512, &bwr) == 0);
    assert(demo_read_events(&c2, &bwr, 1) == 1);
    assert(g_events[0].cmd == ANDROID_BINDER_BR_REPLY_64);
    assert(g_events[0].code == 0x922U);
    assert(g_events[0].payload_size == strlen(r2));
    assert(memcmp(g_events[0].payload, r2, strlen(r2)) == 0);
    printf("  [3-6] transaction and reply round-trip verified for two isolated clients\n");

    /* 7. Malformed serialized operation is rejected without state change. */
    bp_writer_t bad_writer;
    bp_writer_init(&bad_writer, c1.user, ANDROID_BINDER_ABI_X86_64);
    uint8_t one = 0x01U;
    assert(bp_writer_add_txn(&bad_writer, 0, 1U, 0x333U, 0U,
                             0U, 0U, &one, 1U) == 0);
    bad_writer.len = 12U; /* truncated transaction structure */
    int bad_rc = bp_ioctl_write_read(&c1, &bad_writer, 0, &bwr);
    assert(bad_rc == ANDROID_BINDER_PROTO_ERR_TRUNCATED);
    printf("  [7] malformed truncated stream rejected (%d)\n", bad_rc);

    /* 8. Queue exhaustion and recovery through serialized command buffers. */
    for (uint32_t i = 0; i < ANDROID_BINDER_QUEUE_CAPACITY; i++) {
        assert(bp_ctx_send(&c1, 1, 0x400U + i,
                           ANDROID_BINDER_TRANSACTION_TF_ONE_WAY,
                           &one, 1U, 0, &bwr) == 0);
    }
    int full_rc = bp_ctx_send(&c1, 1, 0x999U,
                              ANDROID_BINDER_TRANSACTION_TF_ONE_WAY,
                              &one, 1U, 0, &bwr);
    assert(full_rc == ANDROID_BINDER_PROTO_ERR_QUEUE_FULL);
    for (uint32_t i = 0; i < ANDROID_BINDER_QUEUE_CAPACITY; i++) {
        int _r = bp_ctx_read(&server, 512, &bwr);
        assert(_r == 0);
        int _ne = bp_parse_events(&server, (uint32_t)bwr.read_consumed, g_events, BP_MAX_EVENTS);
        assert(_ne >= 1);
        for (int i = 0; i < _ne; i++) if (g_events[i].data_buffer) (void)bp_free_buffer(&server, g_events[i].data_buffer);
    }
    assert(bp_ctx_send(&c1, 1, 0xAAA0U,
                       ANDROID_BINDER_TRANSACTION_TF_ONE_WAY,
                       &one, 1U, 512, &bwr) == 0);
    int _rr = bp_ctx_read(&server, 512, &bwr);
    assert(_rr == 0);
    int _ne2 = bp_parse_events(&server, (uint32_t)bwr.read_consumed, g_events, BP_MAX_EVENTS);
    assert(_ne2 >= 1);
    for (int i = 0; i < _ne2; i++) if (g_events[i].data_buffer) (void)bp_free_buffer(&server, g_events[i].data_buffer);
    printf("  [8] queue exhaustion rejected (%d); recovered after drain\n", full_rc);

    /* 9. Service destruction and stale-handle rejection. */
    android_binder_protocol_notify_service_destroyed(700);
    assert(android_binder_node_destroy(700) == 0);
    int dead_rc = bp_ctx_send(&c1, 1, 0x555U, 0U, &one, 1U, 256, &bwr);
    assert(dead_rc == ANDROID_BINDER_PROTO_ERR_BAD_HANDLE);

    android_binder_handle_t fresh_service;
    memset(&fresh_service, 0, sizeof(fresh_service));
    assert(android_binder_node_register(700, 0, 200,
                                        ANDROID_SEC_SID_SYSTEM_SERVER,
                                        &fresh_service) == 0);
    assert(fresh_service.generation > service.generation);
    int stale_rc = bp_ctx_send(&c1, 1, 0x555U, 0U, &one, 1U, 256, &bwr);
    assert(stale_rc == ANDROID_BINDER_PROTO_ERR_STALE_HANDLE);
    printf("  [9] dead handle rejected (%d); recreated service rejects old handle (%d)\n",
           dead_rc, stale_rc);

    printf("demo_android_binder_protocol passed!\n");
    return 0;
}
