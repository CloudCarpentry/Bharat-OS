#include <stdio.h>
#include <string.h>
#include <assert.h>
#include "compat/android/android_binder_dist.h"
#include "compat/android/android_personality.h"
#include "compat/android/android_security.h"

/* Mock for bh_translation_event_record in host test environments */
void bh_translation_event_record(int event) {
    (void)event;
}

static android_binder_handle_t register_service(uint32_t service_id,
                                                uint32_t core,
                                                uint32_t pid,
                                                android_sec_sid_t sid) {
    android_binder_handle_t handle;
    memset(&handle, 0, sizeof(handle));
    assert(android_binder_node_register(service_id, core, pid, sid, &handle) == 0);
    assert(handle.service_id == service_id);
    assert(handle.home_core == core);
    assert(handle.generation > 0U);
    return handle;
}

static android_binder_transaction_t make_transaction(android_binder_handle_t target,
                                                     android_binder_msg_type_t type,
                                                     android_sec_sid_t sender_sid,
                                                     uint32_t code,
                                                     void* payload,
                                                     uint32_t payload_size) {
    android_binder_transaction_t txn;
    memset(&txn, 0, sizeof(txn));
    txn.type = type;
    txn.target = target;
    txn.sender_pid = 100;
    txn.sender_euid = 1000;
    txn.sender_sid = sender_sid;
    txn.code = code;
    txn.payload_ptr = payload;
    txn.payload_size = payload_size;
    return txn;
}

static void test_binder_endpoint_and_personality(void) {
    printf("  Testing Binder endpoint and personality initialization...\n");

    android_binder_dist_reset();

    android_binder_endpoint_t ep0, ep1;
    assert(android_binder_dist_init_core(&ep0, 0) == 0);
    assert(ep0.core_id == 0);
    assert(ep0.rx_ring != NULL);
    assert(ep0.tx_ring != NULL);

    assert(android_binder_dist_init_core(&ep1, 1) == 0);
    assert(ep1.core_id == 1);
    assert(ep1.rx_ring != NULL);
    assert(ep1.tx_ring != NULL);

    /* Null endpoint must fail closed */
    assert(android_binder_dist_init_core(NULL, 0) == ANDROID_BINDER_ERR_INVALID_PARAM);
    /* Invalid core ID must fail instead of routing to core zero */
    assert(android_binder_dist_init_core(&ep0, ANDROID_BINDER_MAX_CORES) ==
           ANDROID_BINDER_ERR_INVALID_CORE);

    android_personality_t p;
    memset(&p, 0, sizeof(p));
    assert(android_personality_register(&p) == 0);
    assert(p.base.id == 3); /* PERS_TYPE_ANDROID is 3 */
    assert(strcmp(p.base.name, "Android") == 0);
    assert(p.base.init != NULL);
    assert(p.base.init(&p.base) == 0);
    assert(p.max_binder_nodes_per_core == 1024);
    assert(p.service_manager_root.id == 0);
    assert(p.service_manager_root.generation == 1);
}

static void test_binder_node_and_object_lifecycle(void) {
    printf("  Testing Binder service node lifecycle and object lookup...\n");

    /* ServiceManager root object lookup (ID 0) */
    android_logical_obj_t root_obj;
    assert(android_obj_lookup(0, &root_obj) == 0);
    assert(root_obj.id == 0);
    assert(root_obj.home_core == 0);
    assert(root_obj.generation == 1);

    /* Lookup non-existent object must fail closed */
    assert(android_obj_lookup(999, &root_obj) < 0);

    /* Register dynamic object */
    android_logical_obj_t dyn_obj = {
        .id = 42,
        .home_core = 1,
        .generation = 5,
        .backing_cap = {0}
    };
    assert(android_obj_register(&dyn_obj) == 0);

    android_logical_obj_t queried;
    assert(android_obj_lookup(42, &queried) == 0);
    assert(queried.id == 42);
    assert(queried.home_core == 1);
    assert(queried.generation == 5);

    /* Unregister dynamic object */
    assert(android_obj_unregister(42) == 0);
    assert(android_obj_lookup(42, &queried) < 0);

    /* Unregister root (0) must be rejected */
    assert(android_obj_unregister(0) < 0);
}

static void test_binder_transactions_and_death(void) {
    printf("  Testing Binder transactions, error states, and death notifications...\n");

    android_binder_dist_reset();

    /* Register a test service node */
    android_binder_handle_t handle =
        register_service(100, 0, 10, ANDROID_SEC_SID_SYSTEM_SERVER);
    assert(handle.generation == 1);

    /* Link to death */
    void* cookie = (void*)0xDEADBEEF;
    assert(android_binder_link_to_death(handle, cookie) == 0);

    /* Linking death to non-existent handle must fail closed */
    android_binder_handle_t invalid_handle = { .service_id = 888, .generation = 1 };
    assert(android_binder_link_to_death(invalid_handle, cookie) < 0);

    /* Linking death with NULL cookie must fail closed */
    assert(android_binder_link_to_death(handle, NULL) < 0);

    /* Default legacy transaction to ServiceManager root (generation zero bootstrap) */
    android_binder_transaction_t txn;
    memset(&txn, 0, sizeof(txn));
    assert(android_binder_transact(&txn) == 0);
    assert(android_binder_reply(&txn) == 0);

    /* Valid transaction to node 100 */
    android_binder_transaction_t valid_txn = make_transaction(
        handle, BINDER_TRANS_SYNC, ANDROID_SEC_SID_APP,
        ANDROID_BINDER_ACTION_CALL, NULL, 0);
    assert(android_binder_transact(&valid_txn) == 0);

    /* Asynchronous one-way transaction */
    valid_txn.type = BINDER_TRANS_ASYNC;
    assert(android_binder_transact(&valid_txn) == 0);

    /* Negative: NULL transaction must fail */
    assert(android_binder_transact(NULL) == ANDROID_BINDER_ERR_INVALID_PARAM);
    assert(android_binder_reply(NULL) == ANDROID_BINDER_ERR_INVALID_PARAM);

    /* Negative: Stale generation must fail closed */
    android_binder_transaction_t stale_txn = valid_txn;
    stale_txn.target.generation = 99;
    assert(android_binder_transact(&stale_txn) < 0);

    /* Negative: Non-existent node must fail closed */
    android_binder_transaction_t nonexist_txn = valid_txn;
    nonexist_txn.target.service_id = 777;
    assert(android_binder_transact(&nonexist_txn) < 0);

    /* Negative: Corrupted payload pointer with non-zero size */
    android_binder_transaction_t corrupt_txn = valid_txn;
    corrupt_txn.payload_size = 512;
    corrupt_txn.payload_ptr = NULL;
    assert(android_binder_transact(&corrupt_txn) < 0);

    /* Destroy node 100 (triggers death notification) */
    assert(android_binder_node_destroy(100) == 0);

    /* Transactions to destroyed node must now fail closed */
    assert(android_binder_transact(&valid_txn) < 0);

    android_binder_death_notification_t note;
    assert(android_binder_death_notification_pop(&note) == 0);
    assert(note.handle.service_id == 100);
    assert(note.cookie == cookie);
}

static void test_queue_full_and_recovery(void) {
    printf("  Testing transaction/reply queue exhaustion and recovery...\n");

    android_binder_dist_reset();
    android_binder_handle_t handle =
        register_service(200, 0, 11, ANDROID_SEC_SID_SYSTEM_SERVER);
    android_binder_transaction_t txn = make_transaction(
        handle, BINDER_TRANS_SYNC, ANDROID_SEC_SID_APP,
        ANDROID_BINDER_ACTION_CALL, NULL, 0);

    for (uint32_t i = 0; i < ANDROID_BINDER_QUEUE_CAPACITY; i++) {
        assert(android_binder_transact(&txn) == 0);
    }

    android_binder_diagnostics_t diag;
    android_binder_get_diagnostics(&diag);
    assert(diag.queue_depth_tx == ANDROID_BINDER_QUEUE_CAPACITY);

    /* Exhaustion must be explicit, not silent success. */
    assert(android_binder_transact(&txn) == ANDROID_BINDER_ERR_QUEUE_FULL);
    android_binder_get_diagnostics(&diag);
    assert(diag.tx_queue_full_rejections >= 1U);
    assert(diag.transactions_rejected >= 1U);
    assert(diag.queue_depth_tx == ANDROID_BINDER_QUEUE_CAPACITY);

    /* Consuming one entry recovers the queue. */
    android_binder_transaction_t out;
    assert(android_binder_dequeue(0, 0, &out, NULL, 0) == 0);
    assert(out.target.service_id == 200);
    assert(android_binder_transact(&txn) == 0);

    for (uint32_t i = 0; i < ANDROID_BINDER_QUEUE_CAPACITY; i++) {
        assert(android_binder_dequeue(0, 0, &out, NULL, 0) == 0);
    }
    assert(android_binder_dequeue(0, 0, &out, NULL, 0) ==
           ANDROID_BINDER_ERR_EMPTY);

    /* Reply queue is separate and also rejects exhaustion explicitly. */
    android_binder_transaction_t reply = make_transaction(
        handle, BINDER_REPLY_SYNC, ANDROID_SEC_SID_APP,
        ANDROID_BINDER_ACTION_CALL, NULL, 0);
    for (uint32_t i = 0; i < ANDROID_BINDER_QUEUE_CAPACITY; i++) {
        assert(android_binder_reply(&reply) == 0);
    }
    assert(android_binder_reply(&reply) == ANDROID_BINDER_ERR_QUEUE_FULL);
    android_binder_get_diagnostics(&diag);
    assert(diag.reply_queue_full_rejections >= 1U);
    assert(diag.queue_depth_reply == ANDROID_BINDER_QUEUE_CAPACITY);

    assert(android_binder_dequeue(0, 1, &out, NULL, 0) == 0);
    assert(out.type == BINDER_REPLY_SYNC);
    assert(android_binder_reply(&reply) == 0);
    for (uint32_t i = 0; i < ANDROID_BINDER_QUEUE_CAPACITY; i++) {
        assert(android_binder_dequeue(0, 1, &out, NULL, 0) == 0);
    }
    assert(android_binder_dequeue(0, 1, &out, NULL, 0) ==
           ANDROID_BINDER_ERR_EMPTY);
}

static void test_duplicate_registration_and_refcount(void) {
    printf("  Testing duplicate registration, ownership, and refcount overflow...\n");

    android_binder_dist_reset();
    android_binder_handle_t first =
        register_service(300, 0, 21, ANDROID_SEC_SID_SYSTEM_SERVER);

    /* Same owner gets a bounded reference to the same immutable generation. */
    android_binder_handle_t second;
    memset(&second, 0, sizeof(second));
    assert(android_binder_node_register(300, 0, 21,
                                        ANDROID_SEC_SID_SYSTEM_SERVER,
                                        &second) == 0);
    assert(second.service_id == first.service_id);
    assert(second.generation == first.generation);
    assert(second.home_core == first.home_core);

    /* A different owner must not hijack or duplicate the service. */
    android_binder_handle_t hostile;
    memset(&hostile, 0, sizeof(hostile));
    assert(android_binder_node_register(300, 0, 22, ANDROID_SEC_SID_APP,
                                        &hostile) ==
           ANDROID_BINDER_ERR_ACCESS_DENIED);
    android_binder_diagnostics_t diag;
    android_binder_get_diagnostics(&diag);
    assert(diag.duplicate_registration_rejections >= 1U);
    assert(diag.duplicate_reference_accepts >= 1U);

    /* Invalid owner SID is malformed input. */
    assert(android_binder_node_register(301, 0, 1, ANDROID_SEC_SID_MAX,
                                        &hostile) ==
           ANDROID_BINDER_ERR_MALFORMED);

    /* Bounded reference count rejects overflow instead of wrapping. */
    int overflow_seen = 0;
    for (uint32_t i = 0; i < ANDROID_BINDER_MAX_REFS_PER_NODE + 8U; i++) {
        android_binder_handle_t dup;
        memset(&dup, 0, sizeof(dup));
        int rc = android_binder_node_register(300, 0, 21,
                                              ANDROID_SEC_SID_SYSTEM_SERVER,
                                              &dup);
        if (rc == ANDROID_BINDER_ERR_REF_OVERFLOW) {
            overflow_seen = 1;
            break;
        }
        assert(rc == 0);
    }
    assert(overflow_seen);
    android_binder_get_diagnostics(&diag);
    assert(diag.refcount_overflow_rejections >= 1U);
}

static void test_stale_handle_after_destroy_and_recreate(void) {
    printf("  Testing stale handle rejection across destroy/recreate cycles...\n");

    android_binder_dist_reset();
    android_binder_handle_t old_handle =
        register_service(400, 0, 30, ANDROID_SEC_SID_SYSTEM_SERVER);
    uint32_t previous_generation = old_handle.generation;

    android_binder_transaction_t old_txn = make_transaction(
        old_handle, BINDER_TRANS_SYNC, ANDROID_SEC_SID_APP,
        ANDROID_BINDER_ACTION_CALL, NULL, 0);
    assert(android_binder_transact(&old_txn) == 0);

    for (int cycle = 0; cycle < 32; cycle++) {
        assert(android_binder_node_destroy(400) == 0);
        assert(android_binder_transact(&old_txn) ==
               ANDROID_BINDER_ERR_NOT_FOUND);

        android_binder_handle_t new_handle =
            register_service(400, 0, 30, ANDROID_SEC_SID_SYSTEM_SERVER);
        assert(new_handle.generation > previous_generation);

        android_binder_transaction_t stale = make_transaction(
            old_handle, BINDER_TRANS_SYNC, ANDROID_SEC_SID_APP,
            ANDROID_BINDER_ACTION_CALL, NULL, 0);
        assert(android_binder_transact(&stale) ==
               ANDROID_BINDER_ERR_STALE_HANDLE);

        android_binder_transaction_t fresh = make_transaction(
            new_handle, BINDER_TRANS_SYNC, ANDROID_SEC_SID_APP,
            ANDROID_BINDER_ACTION_CALL, NULL, 0);
        assert(android_binder_transact(&fresh) == 0);

        /* Drain the accepted transaction before the next cycle. */
        android_binder_transaction_t out;
        assert(android_binder_dequeue(0, 0, &out, NULL, 0) == 0);

        old_handle = new_handle;
        previous_generation = new_handle.generation;
    }
    assert(android_binder_node_destroy(400) == 0);

    android_binder_diagnostics_t diag;
    android_binder_get_diagnostics(&diag);
    assert(diag.stale_handle_rejections >= 32U);
    assert(diag.nodes_destroyed >= 32U);
}

static void test_unauthorized_access(void) {
    printf("  Testing unauthorized access and generation-zero bootstrap exceptions...\n");

    android_binder_dist_reset();
    android_binder_handle_t handle =
        register_service(500, 0, 40, ANDROID_SEC_SID_SYSTEM_SERVER);

    /* Isolated app cannot call system server. */
    android_binder_transaction_t denied = make_transaction(
        handle, BINDER_TRANS_SYNC, ANDROID_SEC_SID_ISOLATED_APP,
        ANDROID_BINDER_ACTION_CALL, NULL, 0);
    assert(android_binder_transact(&denied) ==
           ANDROID_BINDER_ERR_ACCESS_DENIED);

    /* Missing caller SID is rejected for non-root handles. */
    denied.sender_sid = ANDROID_SEC_SID_INVALID;
    assert(android_binder_transact(&denied) ==
           ANDROID_BINDER_ERR_ACCESS_DENIED);

    /* Out-of-range caller SID is rejected. */
    denied.sender_sid = ANDROID_SEC_SID_MAX;
    assert(android_binder_transact(&denied) ==
           ANDROID_BINDER_ERR_ACCESS_DENIED);

    /* App calling system server is allowed. */
    android_binder_transaction_t allowed = make_transaction(
        handle, BINDER_TRANS_SYNC, ANDROID_SEC_SID_APP,
        ANDROID_BINDER_ACTION_CALL, NULL, 0);
    assert(android_binder_transact(&allowed) == 0);

    /* Non-root generation-zero handles are stale. */
    android_binder_transaction_t gen_zero = allowed;
    gen_zero.target.generation = 0U;
    assert(android_binder_transact(&gen_zero) ==
           ANDROID_BINDER_ERR_STALE_HANDLE);

    /* Missing call right and unsupported right bits fail closed. */
    android_binder_transaction_t bad_rights = allowed;
    bad_rights.target.rights_flags = 0U;
    assert(android_binder_transact(&bad_rights) ==
           ANDROID_BINDER_ERR_ACCESS_DENIED);
    bad_rights.target.rights_flags = 0x80U;
    assert(android_binder_transact(&bad_rights) ==
           ANDROID_BINDER_ERR_MALFORMED);

    /* Forged home core must not become a routing alias. */
    android_binder_transaction_t wrong_core = allowed;
    wrong_core.target.home_core = 1U;
    assert(android_binder_transact(&wrong_core) ==
           ANDROID_BINDER_ERR_STALE_HANDLE);

    /* Root cannot be destroyed. */
    assert(android_binder_node_destroy(0) ==
           ANDROID_BINDER_ERR_ACCESS_DENIED);

    /* Explicitly authorized legacy root bootstrap request still works. */
    android_binder_transaction_t root_bootstrap;
    memset(&root_bootstrap, 0, sizeof(root_bootstrap));
    assert(android_binder_transact(&root_bootstrap) == 0);
}

static void test_malformed_transaction_and_core(void) {
    printf("  Testing malformed transactions and invalid core routing...\n");

    android_binder_dist_reset();
    android_binder_handle_t handle =
        register_service(600, 1, 50, ANDROID_SEC_SID_SYSTEM_SERVER);
    android_binder_transaction_t valid = make_transaction(
        handle, BINDER_TRANS_SYNC, ANDROID_SEC_SID_APP,
        ANDROID_BINDER_ACTION_CALL, NULL, 0);

    /* Valid routed transaction lands on core 1, not core 0. */
    assert(android_binder_transact(&valid) == 0);
    android_binder_transaction_t out;
    assert(android_binder_dequeue(0, 0, &out, NULL, 0) ==
           ANDROID_BINDER_ERR_EMPTY);
    assert(android_binder_dequeue(1, 0, &out, NULL, 0) == 0);
    assert(out.target.service_id == 600);

    /* Unknown message type is malformed. */
    android_binder_transaction_t bad = valid;
    bad.type = (android_binder_msg_type_t)99;
    assert(android_binder_transact(&bad) == ANDROID_BINDER_ERR_MALFORMED);

    /* Payload pointer and length validation. */
    uint8_t big[ANDROID_BINDER_INLINE_PAYLOAD_MAX + 1U];
    memset(big, 0x5A, sizeof(big));
    bad = valid;
    bad.payload_size = sizeof(big);
    bad.payload_ptr = big;
    assert(android_binder_transact(&bad) ==
           ANDROID_BINDER_ERR_INVALID_PAYLOAD);
    bad = valid;
    bad.payload_size = 1U;
    bad.payload_ptr = NULL;
    assert(android_binder_transact(&bad) ==
           ANDROID_BINDER_ERR_INVALID_PAYLOAD);

    /* Reply type and payload are validated too. */
    android_binder_transaction_t bad_reply = make_transaction(
        handle, BINDER_TRANS_SYNC, ANDROID_SEC_SID_APP,
        ANDROID_BINDER_ACTION_CALL, NULL, 0);
    assert(android_binder_reply(&bad_reply) ==
           ANDROID_BINDER_ERR_MALFORMED);
    bad_reply.type = BINDER_REPLY_SYNC;
    bad_reply.payload_size = sizeof(big);
    bad_reply.payload_ptr = big;
    assert(android_binder_reply(&bad_reply) ==
           ANDROID_BINDER_ERR_INVALID_PAYLOAD);

    /* Invalid core IDs are rejected, never mapped to core zero. */
    assert(android_binder_node_register(601, ANDROID_BINDER_MAX_CORES,
                                        1, ANDROID_SEC_SID_SYSTEM_SERVER,
                                        &out.target) ==
           ANDROID_BINDER_ERR_INVALID_CORE);
    android_binder_transaction_t bad_core = valid;
    bad_core.target.home_core = ANDROID_BINDER_MAX_CORES;
    assert(android_binder_transact(&bad_core) ==
           ANDROID_BINDER_ERR_INVALID_CORE);
    bad_core.type = BINDER_REPLY_SYNC;
    assert(android_binder_reply(&bad_core) ==
           ANDROID_BINDER_ERR_INVALID_CORE);

    android_binder_diagnostics_t diag;
    android_binder_get_diagnostics(&diag);
    assert(diag.queue_depth_tx == 0U);
    assert(diag.invalid_core_rejections >= 3U);
    assert(diag.malformed_rejections >= 2U);
    assert(diag.invalid_payload_rejections >= 3U);
}

static void test_payload_lifetime(void) {
    printf("  Testing bounded payload copy ownership and lifetime...\n");

    android_binder_dist_reset();
    android_binder_handle_t handle =
        register_service(700, 0, 60, ANDROID_SEC_SID_SYSTEM_SERVER);

    uint8_t source[16];
    for (size_t i = 0; i < sizeof(source); i++) {
        source[i] = (uint8_t)(0xA0U + i);
    }

    android_binder_transaction_t txn = make_transaction(
        handle, BINDER_TRANS_SYNC, ANDROID_SEC_SID_APP,
        ANDROID_BINDER_ACTION_CALL, source, sizeof(source));
    assert(android_binder_transact(&txn) == 0);

    /* Mutate and destroy caller storage after submission. */
    memset(source, 0xEE, sizeof(source));

    uint8_t received[ANDROID_BINDER_INLINE_PAYLOAD_MAX];
    memset(received, 0, sizeof(received));
    android_binder_transaction_t out;
    assert(android_binder_dequeue(0, 0, &out, received, sizeof(received)) == 0);
    assert(out.payload_size == 16U);
    assert(out.payload_ptr == received);
    for (size_t i = 0; i < 16U; i++) {
        assert(received[i] == (uint8_t)(0xA0U + i));
    }

    android_binder_diagnostics_t diag;
    android_binder_get_diagnostics(&diag);
    assert(diag.payload_copies >= 1U);
    assert(diag.payload_copy_bytes >= 16U);

    /* Maximum supported payload works. */
    uint8_t max_source[ANDROID_BINDER_INLINE_PAYLOAD_MAX];
    uint8_t max_received[ANDROID_BINDER_INLINE_PAYLOAD_MAX];
    for (size_t i = 0; i < sizeof(max_source); i++) {
        max_source[i] = (uint8_t)(i ^ 0x5AU);
    }
    txn = make_transaction(handle, BINDER_TRANS_SYNC, ANDROID_SEC_SID_APP,
                           ANDROID_BINDER_ACTION_CALL,
                           max_source, sizeof(max_source));
    assert(android_binder_transact(&txn) == 0);
    assert(android_binder_dequeue(0, 0, &out, max_received,
                                  sizeof(max_received)) == 0);
    assert(memcmp(max_received, max_source, sizeof(max_source)) == 0);

    /* Oversized transfer is rejected explicitly instead of aliasing memory. */
    uint8_t oversize[ANDROID_BINDER_INLINE_PAYLOAD_MAX + 1U];
    txn = make_transaction(handle, BINDER_TRANS_SYNC, ANDROID_SEC_SID_APP,
                           ANDROID_BINDER_ACTION_CALL,
                           oversize, sizeof(oversize));
    assert(android_binder_transact(&txn) ==
           ANDROID_BINDER_ERR_INVALID_PAYLOAD);

    /* Receiver buffer too small is rejected without consuming the entry. */
    txn = make_transaction(handle, BINDER_TRANS_SYNC, ANDROID_SEC_SID_APP,
                           ANDROID_BINDER_ACTION_CALL,
                           max_source, sizeof(max_source));
    assert(android_binder_transact(&txn) == 0);
    uint8_t tiny[4];
    assert(android_binder_dequeue(0, 0, &out, tiny, sizeof(tiny)) ==
           ANDROID_BINDER_ERR_INVALID_PAYLOAD);
    assert(android_binder_dequeue(0, 0, &out, max_received,
                                  sizeof(max_received)) == 0);
}

static void test_repeated_creation_destruction_and_cancellation(void) {
    printf("  Testing repeated node lifecycle and pending transaction cancellation...\n");

    android_binder_dist_reset();
    int cookie_a = 1;
    int cookie_b = 2;

    android_binder_handle_t handle =
        register_service(800, 0, 70, ANDROID_SEC_SID_SYSTEM_SERVER);
    assert(android_binder_link_to_death(handle, &cookie_a) == 0);
    assert(android_binder_link_to_death(handle, &cookie_b) == 0);

    android_binder_transaction_t txn = make_transaction(
        handle, BINDER_TRANS_SYNC, ANDROID_SEC_SID_APP,
        ANDROID_BINDER_ACTION_CALL, NULL, 0);
    for (int i = 0; i < 3; i++) {
        assert(android_binder_transact(&txn) == 0);
    }
    android_binder_transaction_t reply = make_transaction(
        handle, BINDER_REPLY_SYNC, ANDROID_SEC_SID_APP,
        ANDROID_BINDER_ACTION_CALL, NULL, 0);
    for (int i = 0; i < 2; i++) {
        assert(android_binder_reply(&reply) == 0);
    }

    assert(android_binder_node_destroy(800) == 0);

    android_binder_diagnostics_t diag;
    android_binder_get_diagnostics(&diag);
    assert(diag.queue_depth_tx == 0U);
    assert(diag.queue_depth_reply == 0U);
    assert(diag.pending_tx_cancelled_on_destroy >= 3U);
    assert(diag.pending_reply_cancelled_on_destroy >= 2U);
    assert(diag.death_notifications_delivered >= 2U);

    /* Old handle cannot be linked or transacted after destruction. */
    assert(android_binder_link_to_death(handle, &cookie_a) ==
           ANDROID_BINDER_ERR_NOT_FOUND);

    android_binder_death_notification_t note;
    assert(android_binder_death_notification_pop(&note) == 0);
    assert(note.cookie == &cookie_a);
    assert(android_binder_death_notification_pop(&note) == 0);
    assert(note.cookie == &cookie_b);
    assert(android_binder_death_notification_pop(&note) ==
           ANDROID_BINDER_ERR_EMPTY);

    android_binder_handle_t fresh =
        register_service(800, 0, 70, ANDROID_SEC_SID_SYSTEM_SERVER);
    assert(fresh.generation > handle.generation);
    assert(android_binder_link_to_death(handle, &cookie_a) ==
           ANDROID_BINDER_ERR_STALE_HANDLE);
    assert(android_binder_transact(&txn) ==
           ANDROID_BINDER_ERR_STALE_HANDLE);
    assert(android_binder_node_destroy(800) == 0);
}

static void test_transaction_and_reply_integrity(void) {
    printf("  Testing client/server transaction and reply integrity...\n");

    android_binder_dist_reset();
    android_binder_handle_t handle =
        register_service(900, 2, 80, ANDROID_SEC_SID_SYSTEM_SERVER);

    uint8_t payload[] = { 0x01U, 0x02U, 0x03U };
    android_binder_transaction_t tx = make_transaction(
        handle, BINDER_TRANS_SYNC, ANDROID_SEC_SID_APP,
        0x1234U, payload, sizeof(payload));
    assert(android_binder_transact(&tx) == 0);

    android_binder_diagnostics_t diag;
    android_binder_get_diagnostics(&diag);
    assert(diag.queue_depth_tx == 1U);
    assert(diag.queue_depth_reply == 0U);

    uint8_t received[ANDROID_BINDER_INLINE_PAYLOAD_MAX];
    android_binder_transaction_t out;
    assert(android_binder_dequeue(2, 0, &out, received, sizeof(received)) == 0);
    assert(out.type == BINDER_TRANS_SYNC);
    assert(out.code == 0x1234U);
    assert(out.sender_sid == ANDROID_SEC_SID_APP);
    assert(out.target.service_id == 900U);
    assert(out.target.generation == handle.generation);
    assert(out.payload_size == sizeof(payload));
    assert(memcmp(received, payload, sizeof(payload)) == 0);

    uint8_t reply_payload[] = { 0xAAU, 0xBBU };
    android_binder_transaction_t reply = make_transaction(
        handle, BINDER_REPLY_SYNC, ANDROID_SEC_SID_APP,
        0x4321U, reply_payload, sizeof(reply_payload));
    assert(android_binder_reply(&reply) == 0);

    android_binder_get_diagnostics(&diag);
    assert(diag.queue_depth_tx == 0U);
    assert(diag.queue_depth_reply == 1U);
    assert(diag.transactions_accepted == 1U);
    assert(diag.replies_accepted == 1U);

    uint8_t reply_received[ANDROID_BINDER_INLINE_PAYLOAD_MAX];
    assert(android_binder_dequeue(2, 1, &out, reply_received,
                                  sizeof(reply_received)) == 0);
    assert(out.type == BINDER_REPLY_SYNC);
    assert(out.code == 0x4321U);
    assert(out.payload_size == sizeof(reply_payload));
    assert(memcmp(reply_received, reply_payload, sizeof(reply_payload)) == 0);

    android_binder_get_diagnostics(&diag);
    assert(diag.queue_depth_reply == 0U);
}

int main(void) {
    printf("Running test_android_binder (Hardened Distributed Binder Suite)...\n");

    test_binder_endpoint_and_personality();
    test_binder_node_and_object_lifecycle();
    test_binder_transactions_and_death();
    test_queue_full_and_recovery();
    test_duplicate_registration_and_refcount();
    test_stale_handle_after_destroy_and_recreate();
    test_unauthorized_access();
    test_malformed_transaction_and_core();
    test_payload_lifetime();
    test_repeated_creation_destruction_and_cancellation();
    test_transaction_and_reply_integrity();

    printf("test_android_binder passed!\n");
    return 0;
}
