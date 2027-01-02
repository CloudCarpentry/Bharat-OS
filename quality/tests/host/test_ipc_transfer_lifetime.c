/* Real endpoint/CSpace/policy/revocation implementation; only machine,
 * allocation, and scheduler plumbing are substituted. Nonblocking operations
 * deliberately avoid pretending that this harness qualifies guest identity. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ipc_endpoint.h"
#include "../../../core/kernel/src/cap/cap_internal.h"
#include "ipc/mk_proto.h"
#include "mm/mem_account.h"
#include "time/ktime.h"
#include <bharat/uapi/syscall_args.h>
#include "syscall/usercopy.h"

static uint32_t test_core;
static size_t live_allocations;
static uint64_t test_ticks;
static bh_thread_t scheduler_thread;
static bool simulate_wakes;
static uint32_t block_count;
static capability_table_t *revoke_on_block_table;
static uint32_t revoke_on_block_cap;
static wait_queue_t *last_receiver_queue;
static bh_thread_t *parked_receiver;
static uint32_t wake_count;
static uint32_t queue_initializations;
static bool fail_allocation;
static bool reenter_allocation;
static capability_table_t *reentered_table;
bool g_pmm_initialized = false;
cpu_local_t g_cpu_locals[MAX_CPUS];
uint32_t g_active_core_count = 2U;

void *kmalloc(size_t size) {
        if (reenter_allocation) {
                reenter_allocation = false;
                reentered_table = cap_table_create();
                assert(reentered_table != NULL);
        }
        if (fail_allocation) return NULL;
        void *result = malloc(size);
        if (result != NULL) ++live_allocations;
        return result;
}
/* A request at address 0 stands for one that cannot be read */
bh_status_t bh_copy_from_user(void *dst, const void *src_user, size_t len) {
        if (src_user == NULL) return BH_ERR_INVALID_ARGUMENT; /* as for some addresses */
        memcpy(dst, src_user, len);
        return BH_OK;
}
void kfree(void *allocation) {
        if (allocation != NULL) --live_allocations;
        free(allocation);
}
uint32_t hal_cpu_get_id(void) { return test_core; }
bool sched_cpu_is_silent(uint32_t cpu) { (void)cpu; return false; }
kstatus_t sched_begin_kernel_work(void) { return K_OK; }
void thread_wait_end_through(const void *table, uint32_t cap_id) { (void)table; (void)cap_id; }
bool thread_waits_through(const void *table, uint32_t cap_id) { (void)table; (void)cap_id; return false; }
hal_irq_state_t hal_irq_save_disable(void) { return 0U; }
void hal_irq_restore(hal_irq_state_t state) { (void)state; }
void arch_cpu_relax(void) { ++test_ticks; }
uint64_t sched_get_ticks(void) { return test_ticks; }
bh_thread_t *sched_current_thread(void) {
        return simulate_wakes ? &scheduler_thread : NULL;
}
void sched_block(void) {
        assert(simulate_wakes);
        /* A waker on another CPU may come before this call, and must find it so */
        assert(sched_current_thread()->state == THREAD_STATE_BLOCKED);
        ++test_ticks;
        ++block_count;
        if (revoke_on_block_table != NULL) {
                assert(cap_table_revoke(revoke_on_block_table, revoke_on_block_cap) == 0);
                revoke_on_block_table = NULL;
        }
}
void sched_wakeup(bh_thread_t *thread) {
        assert(thread != NULL);
        ++wake_count;
}
void sched_wait_queue_init(wait_queue_t *queue) {
        memset(queue, 0, sizeof(*queue));
        if ((++queue_initializations % 2U) == 0U) last_receiver_queue = queue;
}
void sched_wait_queue_enqueue(wait_queue_t *queue, bh_thread_t *thread) {
        (void)queue; (void)thread;
        assert(simulate_wakes);
}
bh_thread_t *sched_wait_queue_dequeue(wait_queue_t *queue) {
        if (queue == last_receiver_queue && parked_receiver != NULL) {
                bh_thread_t *result = parked_receiver;
                parked_receiver = NULL;
                return result;
        }
        return NULL;
}
uint64_t hal_timer_monotonic_ticks(void) { return test_ticks; }
int mk_dispatch_legacy_adapter(const bh_mk_wire_message_t *message) {
        (void)message;
        assert(!"owner-local transfer unexpectedly used the message fabric");
        return -1;
}
bh_kdeadline_t bh_deadline_after_ns(uint64_t duration) { return test_ticks + duration; }
bool bh_deadline_expired(bh_kdeadline_t deadline) { return test_ticks >= deadline; }
void kernel_panic(const char *message) { (void)message; abort(); }
void console_log(int level, const char *format, ...) { (void)level; (void)format; }

static capability_table_t *sender_for_endpoint(capability_table_t *receiver,
                                                                                              uint32_t recv_cap,
                                                                                              uint32_t *send_cap,
                                                                                              uint32_t *source_cap) {
        capability_entry_t endpoint;
        assert(cap_table_lookup(receiver, recv_cap, CAP_TYPE_ENDPOINT,
                                                        CAP_RIGHT_ENDPOINT_RECEIVE, &endpoint) == 0);
        capability_table_t *sender = cap_table_create();
        assert(sender != NULL);
        assert(cap_table_grant(sender, CAP_TYPE_ENDPOINT, endpoint.object_ref,
                                                      CAP_RIGHT_ENDPOINT_SEND, send_cap) == 0);
        assert(cap_table_grant(sender, CAP_TYPE_MEMORY, 0x2000U,
                                                      CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_DELEGATE, source_cap) == 0);
        return sender;
    }

static void queue_transfer(capability_table_t *sender, uint32_t send_cap,
                                                      uint32_t source_cap) {
        const uint32_t payload = 0x12345678U;
        assert(ipc_endpoint_send(sender, send_cap, &payload, sizeof(payload), 0U,
                                                          source_cap, CAP_RIGHT_MEMORY_MAP) == IPC_OK);
}
static int receive_transfer(capability_table_t *receiver, uint32_t recv_cap,
                                                        uint32_t *cap) {
        uint32_t payload = 0U, length = 0U;
        int status = ipc_endpoint_receive(receiver, recv_cap, &payload, sizeof(payload),
                                                                            &length, 0U, cap);
        if (status == IPC_OK) {
                assert(length == sizeof(payload) && payload == 0x12345678U);
        } else {
                assert(length == 0U && (cap == NULL || *cap == 0U));
        }
        return status;
}

static void test_repeated_lifecycle(void) {
        capability_table_t *receiver = cap_table_create();
        uint32_t endpoint_send, endpoint_recv;
        assert(receiver != NULL);
        assert(ipc_endpoint_create(receiver, &endpoint_send, &endpoint_recv) == IPC_OK);
        const uint32_t baseline = receiver->id_allocator.allocated_count;
        for (uint32_t iteration = 0U; iteration < 12000U; ++iteration) {
                uint32_t send_cap, source_cap, received = 99U;
                capability_table_t *sender = sender_for_endpoint(receiver, endpoint_recv,
                                                                                                                &send_cap, &source_cap);
                queue_transfer(sender, send_cap, source_cap);
                /* Occupied endpoint cannot overwrite the pending source locator. */
                const uint32_t other = 0U;
                assert(ipc_endpoint_send(sender, send_cap, &other, sizeof(other), 0U,
                                                                  0U, 0U) == IPC_ERR_WOULD_BLOCK);
                switch (iteration % 4U) {
                case 0:
                        assert(receive_transfer(receiver, endpoint_recv, &received) == IPC_OK);
                        assert(cap_table_lookup(receiver, received, CAP_TYPE_MEMORY,
                                                                        CAP_RIGHT_MEMORY_MAP, NULL) == 0);
                        assert(cap_table_lookup(receiver, received, CAP_TYPE_MEMORY,
                                                                        CAP_RIGHT_DELEGATE, NULL) != 0);
                        assert(cap_table_revoke(receiver, received) == 0);
                        break;
                case 1:
                        assert(cap_table_revoke(sender, source_cap) == 0);
                        assert(receive_transfer(receiver, endpoint_recv, &received) ==
                                      IPC_ERR_CAP_INSTALL_FAILED);
                        break;
                case 2:
                        cap_table_destroy(sender);
                        /* Reuse registry slot/storage before consuming the stale locator. */
                        sender = cap_table_create();
                        assert(sender != NULL);
                        assert(cap_table_grant(sender, CAP_TYPE_MEMORY, 0x9000U,
                                                                      CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_DELEGATE,
                                                                      &source_cap) == 0);
                        assert(receive_transfer(receiver, endpoint_recv, &received) ==
                                      IPC_ERR_CAP_INSTALL_FAILED);
                        break;
                default:
                        /* A receiver declining transfer consumes without allocating a cap. */
                        assert(receive_transfer(receiver, endpoint_recv, NULL) == IPC_OK);
                        break;
                }
                cap_table_destroy(sender);
                assert(receiver->id_allocator.allocated_count == baseline);
                assert(live_allocations == 1U);
        }
        cap_table_destroy(receiver);
        assert(live_allocations == 0U);
}

static void test_saturation_and_stale_epoch(void) {
        capability_table_t *receiver = cap_table_create();
        uint32_t endpoint_send, endpoint_recv, send_cap, source_cap, received;
        assert(ipc_endpoint_create(receiver, &endpoint_send, &endpoint_recv) == IPC_OK);
        capability_table_t *sender = sender_for_endpoint(receiver, endpoint_recv,
                                                                                                        &send_cap, &source_cap);
        static uint32_t filler[BH_CAP_MAX_SLOTS];
        uint32_t count = 0U;
        while (cap_table_grant(receiver, CAP_TYPE_MEMORY, 0x3000U,
                                                      CAP_RIGHT_MEMORY_MAP, &filler[count]) == 0) ++count;
        queue_transfer(sender, send_cap, source_cap);
        received = 99U;
        bh_thread_t waiting = {0};
        parked_receiver = &waiting;
        uint32_t previous_wakes = wake_count;
        assert(receive_transfer(receiver, endpoint_recv, &received) == IPC_ERR_CAP_INSTALL_FAILED);
        assert(parked_receiver == NULL && wake_count == previous_wakes + 1U);
        assert(waiting.ipc_wakeup_reason == IPC_OK && waiting.ipc_deadline_ticks == 0U);
        assert(receiver->id_allocator.allocated_count == BH_CAP_MAX_SLOTS);
        assert(cap_table_revoke(receiver, filler[--count]) == 0);
        assert(receive_transfer(receiver, endpoint_recv, &received) == IPC_OK);
        assert(cap_table_revoke(receiver, received) == 0);
        while (count != 0U) assert(cap_table_revoke(receiver, filler[--count]) == 0);

        bh_cap_locator_t locator;
        assert(bh_cap_transfer_capture(sender, source_cap, CAP_RIGHT_MEMORY_MAP, &locator) == K_OK);
        ++locator.revocation_epoch;
        assert(bh_cap_transfer_install(&locator, receiver, CAP_RIGHT_MEMORY_MAP, &received) == K_ERR_CAP_STALE);
        assert(received == 0U);
        assert(bh_cap_transfer_capture(sender, source_cap, CAP_RIGHT_MEMORY_UNMAP, &locator) != K_OK);
        assert(bh_cap_transfer_capture(sender, source_cap, CAP_RIGHT_NONE, &locator) != K_OK);
        cap_table_destroy(sender);
        cap_table_destroy(receiver);
        assert(live_allocations == 0U);
}

static void test_registry_slot64_and_foreign_owner(void) {
        capability_table_t *tables[BH_CAP_CSPACES_PER_CORE];
        for (uint32_t i = 0U; i < BH_CAP_CSPACES_PER_CORE; ++i) {
                tables[i] = cap_table_create();
                assert(tables[i] != NULL);
        }
        uint32_t cap, received;
        assert(cap_table_grant(tables[63], CAP_TYPE_MEMORY, 0x4000U,
                                                      CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_DELEGATE, &cap) == 0);
        bh_cap_locator_t locator;
        assert(bh_cap_transfer_capture(tables[63], cap, CAP_RIGHT_MEMORY_MAP, &locator) == K_OK);
        assert(bh_cap_transfer_install(&locator, tables[0], CAP_RIGHT_MEMORY_MAP, &received) == K_OK);
        assert(cap_table_revoke(tables[0], received) == 0);
        test_core = 1U;
        capability_table_t *foreign = cap_table_create();
        assert(foreign != NULL && foreign->cspace_id != tables[63]->cspace_id);
        assert(bh_cap_transfer_install(&locator, foreign, CAP_RIGHT_MEMORY_MAP, &received) == K_ERR_DEV_OFFLINE);
        assert(received == 0U);
        assert(bh_cap_transfer_capture(tables[63], cap, CAP_RIGHT_MEMORY_MAP, &locator) == K_ERR_CAP_OWNERSHIP);
        cap_table_destroy(foreign);
        test_core = 0U;
        for (uint32_t i = 0U; i < BH_CAP_CSPACES_PER_CORE; ++i) cap_table_destroy(tables[i]);
        assert(live_allocations == 0U);
    }

static void test_deadline_and_wakeup_revalidation(void) {
        capability_table_t *receiver = cap_table_create();
        uint32_t endpoint_send, endpoint_recv, send_cap, source_cap;
        assert(ipc_endpoint_create(receiver, &endpoint_send, &endpoint_recv) == IPC_OK);
        capability_table_t *sender = sender_for_endpoint(receiver, endpoint_recv,
                                                                                                        &send_cap, &source_cap);
        uint32_t payload = 0x12345678U, received;
        assert(ipc_endpoint_send(sender, send_cap, &payload, sizeof(payload), 0U, 0U, 0U) == IPC_OK);
        test_ticks = 100U;
        block_count = 0U;
        simulate_wakes = true;
        assert(ipc_endpoint_send(sender, send_cap, &payload, sizeof(payload), 3U, 0U, 0U) == IPC_ERR_TIMEOUT);
        assert(test_ticks == 103U && block_count == 3U);
        test_ticks = UINT64_MAX - 2U;
        block_count = 0U;
        assert(ipc_endpoint_send(sender, send_cap, &payload, sizeof(payload), 10U, 0U, 0U) == IPC_ERR_TIMEOUT);
        assert(test_ticks == UINT64_MAX && block_count == 2U);
        test_ticks = 0U;
        revoke_on_block_table = sender;
        revoke_on_block_cap = source_cap;
        assert(ipc_endpoint_send(sender, send_cap, &payload, sizeof(payload), 3U,
                                                          source_cap, CAP_RIGHT_MEMORY_MAP) == IPC_ERR_CAP_TRANSFER_NOT_ALLOWED);
        assert(receive_transfer(receiver, endpoint_recv, &received) == IPC_OK);
        revoke_on_block_table = receiver;
        revoke_on_block_cap = endpoint_recv;
        uint32_t length = 99U;
        assert(ipc_endpoint_receive(receiver, endpoint_recv, &payload, sizeof(payload),
                                                                &length, 3U, &received) == IPC_ERR_PERM);
        assert(length == 0U && received == 0U);
        simulate_wakes = false;
        cap_table_destroy(sender);
        cap_table_destroy(receiver);
        assert(live_allocations == 0U);
}

static void test_create_reservation_and_allocation_failure(void) {
        reenter_allocation = true;
        capability_table_t *outer = cap_table_create();
        assert(outer != NULL && reentered_table != NULL);
        assert(outer->registry_slot != reentered_table->registry_slot);
        assert(outer->cspace_id != reentered_table->cspace_id);
        cap_table_destroy(reentered_table);
        cap_table_destroy(outer);
        reentered_table = NULL;
        assert(live_allocations == 0U);

        fail_allocation = true;
        capability_table_t *bootstrap = cap_table_create();
        assert(bootstrap != NULL);
        assert(cap_table_create() == NULL);
        for (uint32_t i = 0U; i < BH_CAP_CSPACES_PER_CORE; ++i) {
                assert(!g_cap_cspace_registry[0][i].reserved);
        }
        cap_table_destroy(bootstrap);
        fail_allocation = false;
        outer = cap_table_create();
        assert(outer != NULL);
        cap_table_destroy(outer);
        assert(live_allocations == 0U);
}

static void test_registry_generation_retirement(void) {
        for (uint32_t i = 0U; i < BH_CAP_CSPACES_PER_CORE; ++i) {
                assert(g_cap_cspace_registry[0][i].table == NULL);
                g_cap_cspace_registry[0][i].generation = BH_CAP_CSPACE_GENERATION_MAX;
}
        assert(cap_table_create() == NULL);
        g_cap_cspace_registry[0][0].generation = BH_CAP_CSPACE_GENERATION_MAX - 1U;
        capability_table_t *last = cap_table_create();
        assert(last != NULL && last->registry_slot == 0U);
        assert(g_cap_cspace_registry[0][0].generation == BH_CAP_CSPACE_GENERATION_MAX);
        cap_table_destroy(last);
        assert(cap_table_create() == NULL);
        assert(live_allocations == 0U);
}

static void test_authenticated_envelope_lifecycle(void) {
    capability_table_t *receiver = cap_table_create();
    uint32_t endpoint_send, endpoint_recv;
    assert(receiver != NULL);
    assert(ipc_endpoint_create(receiver, &endpoint_send, &endpoint_recv) == IPC_OK);

    uint32_t send_cap, mem_cap;
    capability_table_t *sender = sender_for_endpoint(receiver, endpoint_recv, &send_cap, &mem_cap);
    assert(sender != NULL);

    ipc_provenance_t prov = {
        .sender_pid = 0xABCD1234ULL,
        .sender_process_object_id = 0x567890ULL,
        .sender_cspace_id = sender->cspace_id,
        .sender_owner_core = sender->owner_core,
        .has_provenance = 1U,
    };

    /* 1. Send with memory capability -> mapped to authority_cap in envelope */
    uint32_t payload = 0xCAFEBABEU;
    assert(ipc_endpoint_send_ex(sender, send_cap, &payload, sizeof(payload), 0U,
                                mem_cap, CAP_RIGHT_MEMORY_MAP, &prov) == IPC_OK);

    bh_ipc_receive_envelope_v1_t env = {0};
    uint32_t received_payload = 0U, received_len = 0U;
    assert(ipc_endpoint_receive_envelope(receiver, endpoint_recv, &received_payload,
                                         sizeof(received_payload), &received_len, 0U, &env) == IPC_OK);
    assert(received_len == sizeof(payload) && received_payload == 0xCAFEBABEU);
    assert(env.version == BH_IPC_RECEIVE_ENVELOPE_VERSION_V1);
    assert(env.struct_size == sizeof(bh_ipc_receive_envelope_v1_t));
    assert((env.valid_fields & BH_IPC_ENVELOPE_F_SENDER_PID) != 0);
    assert((env.valid_fields & BH_IPC_ENVELOPE_F_SENDER_PROCESS_OBJECT) != 0);
    assert((env.valid_fields & BH_IPC_ENVELOPE_F_SENDER_CSPACE) != 0);
    assert((env.valid_fields & BH_IPC_ENVELOPE_F_SENDER_OWNER_CORE) != 0);
    assert((env.valid_fields & BH_IPC_ENVELOPE_F_AUTHORITY_CAP) != 0);
    assert((env.valid_fields & BH_IPC_ENVELOPE_F_REPLY_SEND_CAP) == 0);
    assert((env.valid_fields & BH_IPC_ENVELOPE_F_BOOT_SESSION) == 0);
    assert((env.valid_fields & BH_IPC_ENVELOPE_F_SERVICE_INCARNATION) == 0);
    assert(env.sender_pid == 0xABCD1234ULL);
    assert(env.sender_process_object_id == 0x567890ULL);
    assert(env.sender_cspace_id == sender->cspace_id);
    assert(env.sender_owner_core == sender->owner_core);
    assert(env.authority_cap != 0U);
    assert(env.authority_object_type == CAP_TYPE_MEMORY);
    assert(env.authority_rights == CAP_RIGHT_MEMORY_MAP);
    assert(env.reply_send_cap == 0U);
    assert(env.boot_session_id == 0U);
    assert(env.service_incarnation_id == 0U);
    assert(cap_table_revoke(receiver, env.authority_cap) == 0);

    /* 2. Send with endpoint send capability -> mapped to reply_send_cap */
    uint32_t reply_send, reply_recv;
    assert(ipc_endpoint_create(sender, &reply_send, &reply_recv) == IPC_OK);
    assert(ipc_endpoint_send_ex(sender, send_cap, &payload, sizeof(payload), 0U,
                                reply_send, CAP_RIGHT_ENDPOINT_SEND, &prov) == IPC_OK);

    memset(&env, 0, sizeof(env));
    assert(ipc_endpoint_receive_envelope(receiver, endpoint_recv, &received_payload,
                                         sizeof(received_payload), &received_len, 0U, &env) == IPC_OK);
    assert(env.reply_send_cap != 0U);
    assert(env.authority_cap == 0U);
    assert((env.valid_fields & BH_IPC_ENVELOPE_F_REPLY_SEND_CAP) != 0);
    assert((env.valid_fields & BH_IPC_ENVELOPE_F_AUTHORITY_CAP) == 0);
    assert(cap_table_revoke(receiver, env.reply_send_cap) == 0);

        /* 3. Dual capability transfer (authority_cap + reply_send_cap) */
        prov.reply_cap_to_send = reply_send;
        prov.reply_cap_send_rights = CAP_RIGHT_ENDPOINT_SEND;
        assert(ipc_endpoint_send_ex(sender, send_cap, &payload, sizeof(payload), 0U,
                                                                mem_cap, CAP_RIGHT_MEMORY_MAP, &prov) == IPC_OK);
        memset(&env, 0, sizeof(env));
        assert(ipc_endpoint_receive_envelope(receiver, endpoint_recv, &received_payload,
                                                                                  sizeof(received_payload), &received_len, 0U, &env) == IPC_OK);
        assert(env.authority_cap != 0U);
        assert(env.reply_send_cap != 0U);
        assert((env.valid_fields & BH_IPC_ENVELOPE_F_AUTHORITY_CAP) != 0);
        assert((env.valid_fields & BH_IPC_ENVELOPE_F_REPLY_SEND_CAP) != 0);
        assert(cap_table_revoke(receiver, env.authority_cap) == 0);
        assert(cap_table_revoke(receiver, env.reply_send_cap) == 0);

    /* 4. What the kernel knows about the sender's start and launch arrives as it is */
    prov.reply_cap_to_send = 0U;
    prov.boot_session_id = 0xB0070001ULL;
    prov.service_incarnation_id = prov.sender_process_object_id;
    assert(ipc_endpoint_send_ex(sender, send_cap, &payload, sizeof(payload), 0U, 0U, 0U, &prov) == IPC_OK);
    assert(ipc_endpoint_receive_envelope(receiver, endpoint_recv, &received_payload,
                                         sizeof(received_payload), &received_len, 0U, &env) == IPC_OK);
    assert((env.valid_fields & BH_IPC_ENVELOPE_F_BOOT_SESSION) != 0 && env.boot_session_id == 0xB0070001ULL);
    assert((env.valid_fields & BH_IPC_ENVELOPE_F_SERVICE_INCARNATION) != 0 &&
           env.service_incarnation_id == env.sender_process_object_id);

    cap_table_destroy(sender);
    cap_table_destroy(receiver);
    assert(live_allocations == 0U);
}

/* Who may receive from a bound endpoint is the same program for as long as it exists */
static void test_bound_endpoint_stays_with_its_program(void) {
    capability_table_t *program = cap_table_create();
    capability_table_t *other = cap_table_create();
    uint32_t send = 0U, receive = 0U, taken = 0U, length = 0U, word = 7U;
    bh_cap_locator_t offer;
    assert(ipc_endpoint_create_bound(program, &send, &receive) == IPC_OK);
    assert(cap_table_delegate(program, other, receive, CAP_RIGHT_ENDPOINT_RECEIVE, &taken) != 0);
    assert(bh_cap_transfer_capture(program, receive, CAP_RIGHT_ENDPOINT_RECEIVE, &offer) != K_OK);
    /* but anybody may be let to send to it */
    assert(cap_table_delegate(program, other, send, CAP_RIGHT_ENDPOINT_SEND, &taken) == 0);
    assert(ipc_endpoint_send(other, taken, &word, sizeof(word), 0U, 0U, 0U) == IPC_OK);
    word = 0U;
    assert(ipc_endpoint_receive(program, receive, &word, sizeof(word), &length, 0U, NULL) == IPC_OK &&
           word == 7U);
    /* until the program is gone */
    assert(cap_table_destroy(program) == K_OK);
    assert(ipc_endpoint_send(other, taken, &word, sizeof(word), 0U, 0U, 0U) != IPC_OK);
    assert(cap_table_destroy(other) == K_OK && live_allocations == 0U);
}

static void test_endpoint_close_cancel_and_reclamation(void) {
        for (uint32_t i = 0U; i < BH_CAP_CSPACES_PER_CORE; ++i) {
                g_cap_cspace_registry[0][i].generation = 0U;
        }

        capability_table_t *owner = cap_table_create();
        assert(owner != NULL);

        uint32_t initial_active = ipc_endpoint_active_count_for_core(0U);
        assert(initial_active == 0U);
        for (uint32_t i = 0U; i < 1000U; ++i) {
                uint32_t s_cap = 0U, r_cap = 0U;
                assert(ipc_endpoint_create(owner, &s_cap, &r_cap) == IPC_OK);
                assert(ipc_endpoint_active_count_for_core(0U) == 1U);

                uint32_t s_cap2 = 0U;
                assert(cap_table_delegate(owner, owner, s_cap, CAP_RIGHT_ENDPOINT_SEND, &s_cap2) == 0);
                assert(cap_table_revoke(owner, s_cap2) == 0);

                uint32_t msg = 0x55AA55AAU, out_msg = 0U, out_len = 0U;
                assert(ipc_endpoint_send(owner, s_cap, &msg, sizeof(msg), 0U, 0U, 0U) == IPC_OK);
                assert(ipc_endpoint_receive(owner, r_cap, &out_msg, sizeof(out_msg), &out_len, 0U, NULL) == IPC_OK);
                assert(out_msg == msg);

                assert(ipc_endpoint_owner_close(owner, r_cap) == IPC_OK);
                assert(ipc_endpoint_send(owner, s_cap, &msg, sizeof(msg), 0U, 0U, 0U) == IPC_ERR_CLOSED);

                assert(cap_table_revoke(owner, s_cap) == 0);
                assert(ipc_endpoint_active_count_for_core(0U) == 1U);
                assert(cap_table_revoke(owner, r_cap) == 0);
                assert(ipc_endpoint_active_count_for_core(0U) == 0U);
        }

        uint32_t s_cap = 0U, r_cap = 0U;
        assert(ipc_endpoint_create(owner, &s_cap, &r_cap) == IPC_OK);
        ipc_endpoint_cancel_all_for_thread(&scheduler_thread, IPC_ERR_CANCELLED);
        assert(cap_table_revoke(owner, s_cap) == 0);
        assert(cap_table_revoke(owner, r_cap) == 0);
        assert(ipc_endpoint_active_count_for_core(0U) == 0U);

        cap_table_destroy(owner);
        assert(live_allocations == 0U);
}

static capability_table_t *table_of(bh_process_t *program) {
        assert(cap_table_init_for_process(program) == 0);
        return program->security_sandbox_ctx;
}

/* A program is refused at its limit, and an endpoint counts until nobody can use it. */
static void test_endpoints_are_limited(void) {
        bh_process_t greedy = {.process_id = 21U, .account = mem_account_create(1U << 20)};
        bh_process_t other = {.process_id = 22U, .account = mem_account_create(1U << 20)};
        capability_table_t *table = table_of(&greedy);
        capability_table_t *others = table_of(&other);
        mem_account_t *account = greedy.account;
        const uint32_t *count = &account->objects[MEM_ACCOUNT_ENDPOINTS];
        account->object_limit[MEM_ACCOUNT_ENDPOINTS] = 2U;

        uint32_t send[3] = {0U}, receive[3] = {0U}, lent = 0U;
        assert(ipc_endpoint_create(table, &send[0], &receive[0]) == IPC_OK && *count == 1U);
        assert(ipc_endpoint_create(table, &send[1], &receive[1]) == IPC_OK && *count == 2U);
        assert(ipc_endpoint_create(table, &send[2], &receive[2]) == IPC_ERR_QUOTA);
        assert(*count == 2U && ipc_endpoint_active_count_for_core(0U) == 2U);
        assert(ipc_endpoint_create(others, &send[2], &receive[2]) == IPC_OK && *count == 2U);

        /* The other program still holds what the greedy one has closed */
        assert(cap_table_delegate(table, others, send[0], CAP_RIGHT_ENDPOINT_SEND, &lent) == 0);
        assert(ipc_endpoint_owner_close(table, receive[0]) == IPC_OK);
        assert(cap_table_revoke(table, receive[0]) == 0 && *count == 2U);
        assert(ipc_endpoint_create(table, &send[0], &receive[0]) == IPC_ERR_QUOTA);
        assert(cap_table_revoke(others, lent) == 0 && *count == 2U);
        assert(cap_table_revoke(table, send[0]) == 0 && *count == 1U);
        assert(ipc_endpoint_create(table, &send[0], &receive[0]) == IPC_OK && *count == 2U);

        /* A lower limit takes nothing away */
        account->object_limit[MEM_ACCOUNT_ENDPOINTS] = 0U;
        assert(cap_table_revoke(table, send[0]) == 0 && cap_table_revoke(table, receive[0]) == 0);
        assert(*count == 1U);
        assert(ipc_endpoint_create(table, &send[0], &receive[0]) == IPC_ERR_QUOTA);

        /* No room for the first or the second capability, and then no free endpoint */
        account->object_limit[MEM_ACCOUNT_ENDPOINTS] = MEM_ACCOUNT_NO_LIMIT;
        uint32_t filler = 0U, last = 0U;
        fail_allocation = true;
        while (cap_table_grant(table, CAP_TYPE_MEMORY, 0x1000U, CAP_RIGHT_MEMORY_MAP, &filler) == 0)
                last = filler;
        assert(ipc_endpoint_create(table, &send[0], &receive[0]) == IPC_ERR_NO_SPACE);
        assert(*count == 1U);
        assert(cap_table_revoke(table, last) == 0);
        assert(ipc_endpoint_create(table, &send[0], &receive[0]) == IPC_ERR_NO_SPACE);
        assert(*count == 1U && ipc_endpoint_active_count_for_core(0U) == 2U);
        fail_allocation = false;
        uint32_t made = 0U;
        while (ipc_endpoint_create(table, &send[0], &receive[0]) == IPC_OK) ++made;
        assert(made == BHARAT_IPC_ENDPOINTS_PER_CORE - 2U && *count == made + 1U);

        /* All of them go with the program, and its account after them */
        assert(cap_table_destroy(table) == K_OK && *count == 0U && account->refs == 1U);
        assert(cap_table_destroy(others) == K_OK);
        assert(ipc_endpoint_active_count_for_core(0U) == 0U);
        mem_account_put(account);
        mem_account_put(other.account);
        assert(live_allocations == 0U);
}

/* One receive ends without a message, whoever comes first, and no message gets lost by it. */
static void test_notifications(void) {
        capability_table_t *table = cap_table_create();
        uint32_t send = 0U, receive = 0U, length = 0U, out = 0U;
        const uint32_t message = 7U;
        capability_entry_t entry;
        bh_ipc_receive_envelope_v1_t envelope;
        assert(ipc_endpoint_create(table, &send, &receive) == IPC_OK);
        assert(cap_table_lookup(table, receive, CAP_TYPE_ENDPOINT, CAP_RIGHT_ENDPOINT_RECEIVE,
                                &entry) == 0);

        /* Nobody waits: the next one is told, once for all of them, before the message */
        const uint32_t wakes = wake_count;
        assert(ipc_endpoint_send(table, send, &message, sizeof(message), 0U, 0U, 0U) == IPC_OK);
        ipc_endpoint_notify(entry.object_ref);
        ipc_endpoint_notify(entry.object_ref);
        assert(wake_count == wakes);
        assert(ipc_endpoint_receive(table, receive, &out, sizeof(out), &length, 0U, NULL) ==
               IPC_ERR_NOTIFIED && length == 0U);
        assert(ipc_endpoint_receive(table, receive, &out, sizeof(out), &length, 0U, NULL) == IPC_OK &&
               out == message);
        assert(ipc_endpoint_receive(table, receive, &out, sizeof(out), &length, 0U, NULL) ==
               IPC_ERR_WOULD_BLOCK);
        ipc_endpoint_notify(entry.object_ref);
        assert(ipc_endpoint_receive_envelope(table, receive, &out, sizeof(out), &length, 0U,
                                             &envelope) == IPC_ERR_NOTIFIED);

        /* Somebody waits */
        bh_thread_t waiter = {.ipc_wakeup_reason = IPC_ERR_TIMEOUT, .ipc_deadline_ticks = 5U};
        parked_receiver = &waiter;
        ipc_endpoint_notify(entry.object_ref);
        assert(wake_count == wakes + 1U && parked_receiver == NULL);
        assert(waiter.ipc_wakeup_reason == IPC_OK && waiter.ipc_deadline_ticks == 0U);
        assert(ipc_endpoint_receive(table, receive, &out, sizeof(out), &length, 0U, NULL) ==
               IPC_ERR_NOTIFIED);

        /* The endpoint is gone, and its place has another one */
        ipc_endpoint_notify(entry.object_ref);
        assert(cap_table_revoke(table, send) == 0 && cap_table_revoke(table, receive) == 0);
        ipc_endpoint_notify(entry.object_ref);
        assert(ipc_endpoint_create(table, &send, &receive) == IPC_OK);
        ipc_endpoint_notify(entry.object_ref);
        assert(ipc_endpoint_receive(table, receive, &out, sizeof(out), &length, 0U, NULL) ==
               IPC_ERR_WOULD_BLOCK);
        assert(cap_table_destroy(table) == K_OK && live_allocations == 0U);
}

static kstatus_t ask_same(capability_table_t *table, uint32_t own, uint32_t presented, uint64_t rights) {
    const bh_cap_same_object_t request = {.version = BH_CAP_SAME_OBJECT_VERSION,
        .struct_size = sizeof(request), .presented_cap = presented, .required_rights = rights};
    return cap_same_object_invoke(table, table->owner_pid, own, (uintptr_t)&request, 0U);
}

/* Every yes and every no of BH_CAP_OP_SAME_OBJECT */
static void test_same_object(void) {
    const uint64_t send = CAP_RIGHT_ENDPOINT_SEND, receive = CAP_RIGHT_ENDPOINT_RECEIVE;
    const uint64_t manage = CAP_RIGHT_PROCESS_MANAGE;
    capability_table_t *service = cap_table_create();
    capability_table_t *client = cap_table_create();
    uint32_t own_send, own, other_send, other, first, second, process[3], memory, executable;
    assert(service != NULL && client != NULL);
    service->owner_pid = 7U;
    assert(ipc_endpoint_create(service, &own_send, &own) == IPC_OK);
    assert(ipc_endpoint_create(service, &other_send, &other) == IPC_OK);
    assert(cap_table_grant(service, CAP_TYPE_PROCESS, 0x1000U, manage | CAP_RIGHT_QUERY, &process[0]) == 0);
    assert(cap_table_grant(service, CAP_TYPE_PROCESS, 0x1000U, CAP_RIGHT_QUERY, &process[1]) == 0);
    assert(cap_table_grant(service, CAP_TYPE_PROCESS, 0x2000U, manage, &process[2]) == 0);
    assert(cap_table_grant(service, CAP_TYPE_MEMORY, 0x1000U, CAP_RIGHT_MEMORY_MAP, &memory) == 0);
    assert(cap_table_grant(service, CAP_TYPE_EXECUTABLE, 0x1000U, CAP_RIGHT_EXECUTE, &executable) == 0);

    /* Yes: the same object, and the presented capability has all the rights */
    assert(ask_same(service, own, own_send, send) == K_OK);
    assert(ask_same(service, own_send, own, receive) == K_OK);
    assert(ask_same(service, own, own, receive) == K_OK);
    assert(ask_same(service, process[1], process[0], manage) == K_OK);
    assert(ask_same(service, process[0], process[1], CAP_RIGHT_QUERY) == K_OK);

    /* No, always the same one */
    assert(ask_same(service, own, other_send, send) == K_ERR_DENIED);          /* object */
    assert(ask_same(service, process[0], process[2], manage) == K_ERR_DENIED);
    assert(ask_same(service, own, own_send, receive) == K_ERR_DENIED);         /* rights */
    assert(ask_same(service, own, own_send, send | receive) == K_ERR_DENIED);
    assert(ask_same(service, process[0], process[1], manage) == K_ERR_DENIED);
    assert(ask_same(service, own, process[0], send) == K_ERR_DENIED);          /* type */
    assert(ask_same(service, process[0], memory, manage) == K_ERR_DENIED);     /* the same number */
    assert(ask_same(service, own, 0U, send) == K_ERR_DENIED);                  /* unknown */
    assert(ask_same(service, own, UINT32_MAX, send) == K_ERR_DENIED);
    assert(ask_same(service, own, own_send + (1U << BH_CAP_GEN_SHIFT), send) == K_ERR_DENIED);

    /* What a client got and passed on again is as good, until the service takes it back */
    assert(cap_table_delegate(service, client, own_send, send | CAP_RIGHT_DELEGATE, &first) == 0);
    assert(cap_table_delegate(client, service, first, send, &second) == 0);
    assert(ask_same(service, own, second, send) == K_OK);
    assert(ask_same(service, own, second, CAP_RIGHT_DELEGATE) == K_ERR_DENIED);
    assert(cap_table_revoke(client, first) == 0);
    assert(ask_same(service, own, second, send) == K_ERR_DENIED);              /* revoked */
    for (uint32_t i = 0;; ++i) { /* until its slot is used again */
        assert(i < BH_CAP_MAX_SLOTS && cap_table_delegate(service, service, own_send, send, &first) == 0);
        if (bh_cap_index(first) == bh_cap_index(second)) break;
    }
    assert(first != second);
    assert(ask_same(service, own, first, send) == K_OK);
    assert(ask_same(service, own, second, send) == K_ERR_DENIED);

    /* A revoke that a CPU has not confirmed yet */
    capability_entry_t *entry = cap_table_find(service, first);
    entry->state = CAP_STATE_REVOKING;
    assert(ask_same(service, own, first, send) == K_ERR_DENIED);
    assert(ask_same(service, first, own_send, send) == K_ERR_CAP_INVALID);
    entry->state = CAP_STATE_LIVE;

    /* The caller's own capability, or its request, is not in order */
    assert(ask_same(service, 0U, own_send, send) == K_ERR_CAP_INVALID);
    assert(ask_same(service, second, own_send, send) == K_ERR_CAP_INVALID);
    assert(ask_same(service, memory, memory, CAP_RIGHT_MEMORY_MAP) == K_ERR_UNSUPPORTED);
    assert(ask_same(service, executable, executable, CAP_RIGHT_EXECUTE) == K_ERR_UNSUPPORTED);
    assert(ask_same(service, own, own_send, 0U) == K_ERR_INVALID_ARG);
    assert(ask_same(service, own, own_send, send | manage) == K_ERR_INVALID_ARG);
    assert(ask_same(service, own, own_send, 1ULL << 63) == K_ERR_INVALID_ARG);
    const bh_cap_same_object_t good = {.version = BH_CAP_SAME_OBJECT_VERSION,
        .struct_size = sizeof(good), .presented_cap = own_send, .required_rights = send};
    assert(cap_same_object_invoke(service, 7U, own, (uintptr_t)&good, 0U) == K_OK);
    assert(cap_same_object_invoke(service, 7U, own, (uintptr_t)&good, 1U) == K_ERR_INVALID_ARG);
    assert(cap_same_object_invoke(service, 7U, own, 0U, 0U) == K_ERR_FAULT);
    assert(cap_same_object_invoke(service, 8U, own, (uintptr_t)&good, 0U) == K_ERR_CAP_INVALID); /* not its table */
    bh_cap_same_object_t bad = good;
    bad.version = 2U;
    assert(cap_same_object_invoke(service, 7U, own, (uintptr_t)&bad, 0U) == K_ERR_INVALID_ARG);
    bad = good;
    bad.struct_size = sizeof(bad) + 8U;
    assert(cap_same_object_invoke(service, 7U, own, (uintptr_t)&bad, 0U) == K_ERR_INVALID_ARG);
    bad = good;
    bad.flags = 1U;
    assert(cap_same_object_invoke(service, 7U, own, (uintptr_t)&bad, 0U) == K_ERR_INVALID_ARG);

    /* Nobody can receive any more: two capabilities to nothing are not the same object */
    assert(ask_same(service, other_send, other_send, send) == K_OK);
    assert(cap_table_revoke(service, other) == 0);
    assert(ask_same(service, other_send, other_send, send) != K_OK);

    cap_table_destroy(client);
    cap_table_destroy(service);
    assert(live_allocations == 0U);
}

int main(void) {
    test_same_object();
    test_notifications();
    test_endpoints_are_limited();
    test_authenticated_envelope_lifecycle();
    test_bound_endpoint_stays_with_its_program();
    test_repeated_lifecycle();
    test_saturation_and_stale_epoch();
    test_registry_slot64_and_foreign_owner();
    test_deadline_and_wakeup_revalidation();
    test_create_reservation_and_allocation_failure();
    test_registry_generation_retirement();
        test_endpoint_close_cancel_and_reclamation();
        puts("PASS: 12000 real endpoint/cap transfer/revoke/teardown cycles; saturation, stale epoch, slot64, foreign owner, close/cancel/reclaim");
    return 0;
}
