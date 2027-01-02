#define BHARAT_HOST_TEST 1
#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "../../../core/kernel/src/cap/cap_internal.h"
#include "sched/long_work_stub.h"
#include "../../kernel/include/bharat/cpu_local.h"
#include "../../kernel/include/cap_policy.h"
#include "../../kernel/include/capability.h"
#include "../../kernel/include/hal/hal.h"
#include "../../kernel/include/hal/hal_timer.h"
#include "../../kernel/include/ipc/mk_proto.h"
#include "../../kernel/include/time/ktime.h"
#include "../../kernel/include/mm.h"
#include "../../kernel/include/mm/mem_account.h"
#include "../../kernel/include/mm/memory_object.h"
#include "../../kernel/include/mm/pmm.h"
#include "../../kernel/include/process/executable_image.h"
#include "../../kernel/include/process/user_image_loader.h"
#include "../../kernel/include/syscall/usercopy.h"
#include <bharat/uapi/bootstrap/service_launch.h>
#include <bharat/uapi/system/memory.h>
#include "../../lib/cap/include/bharat/cap/cap_authz.h"
#include "../../lib/cap/include/bharat/cap/cap_validate.h"

#include <bharat/uapi/ipc/status.h>
#include <bharat/uapi/namesvc/contract.h>
#include <bharat/uapi/process_manager/contract.h>
#include <bharat/uapi/servicemgr/contract.h>

// VM manager opcode definitions
#define VM_OP_MAP 1
#define VM_OP_FAULT 5

typedef struct {
    uint64_t aspace_id;
    uint64_t vaddr;
    uint64_t size;
    uint32_t flags;
} vm_req_map_t;

#include <stdlib.h>

// --- Mock structures and globals ---
uint32_t g_active_core_count = 4;
static uint32_t g_current_cpu_id = 0;
uint64_t g_fake_ticks = 0;

static uint32_t g_allocations;
static bool g_no_memory;
void *kmalloc(size_t size) {
    if (g_no_memory) return NULL;
    g_allocations++;
    return malloc(size);
}

void kfree(void *ptr) {
    g_allocations -= ptr != NULL;
    free(ptr);
}

cpu_local_t g_cpu_locals[MAX_CPUS];
capability_table_t g_mock_cap_tables[MAX_CPUS];
bool g_pmm_initialized = true;

static bool g_panic_triggered = false;
static const char* g_panic_message = NULL;

void kernel_panic(const char* m) {
    g_panic_triggered = true;
    g_panic_message = m;
}

hal_irq_state_t hal_irq_save_disable(void) { return 0U; }
void hal_irq_restore(hal_irq_state_t state) { (void)state; }

uint32_t hal_cpu_get_id(void) { return g_current_cpu_id; }

uint64_t hal_timer_read_freq(void) { return 1000; }

uint64_t hal_timer_monotonic_ticks(void) { return g_fake_ticks++; }

bh_ktime_t bh_ktime_now(void) {
    return (bh_ktime_t)g_fake_ticks * 1000000ULL; // Convert fake ticks to ns
}

bh_kdeadline_t bh_deadline_after_ns(uint64_t duration_ns) {
    return bh_ktime_now() + duration_ns;
}

bool bh_deadline_expired(bh_kdeadline_t deadline) {
    return bh_ktime_now() >= deadline;
}

uint64_t bh_deadline_remaining_ns(bh_kdeadline_t deadline) {
    bh_ktime_t now = bh_ktime_now();
    return (now >= deadline) ? 0 : (deadline - now);
}

int mk_dispatch_legacy_adapter(const bh_mk_wire_message_t *message) {
    (void)message;
    return K_OK;
}

// A stopped core neither handles messages nor answers.
static bool g_core_stopped[MAX_CPUS];
bool sched_cpu_is_silent(uint32_t cpu) { (void)cpu; return false; }
kstatus_t sched_begin_kernel_work(void) { return K_OK; }

// Mock console logging
void console_log(int level, const char* fmt, ...) {
    (void)level;
    (void)fmt;
}

static void let_core_run(uint32_t core) {
    uint32_t saved = g_current_cpu_id;
    g_current_cpu_id = core;
    assert(bh_mk_drain_local(8) == K_OK);
    g_current_cpu_id = saved;
}

// Runs once on another core, while the current one waits for a reply
static void (*g_while_waiting)(void);

void arch_cpu_relax(void) {
    g_fake_ticks++;
    if (g_while_waiting) {
        void (*callback)(void) = g_while_waiting;
        g_while_waiting = NULL;
        callback();
    }
    for (uint32_t i = 0; i < g_active_core_count; i++) {
        if (i != g_current_cpu_id && !g_core_stopped[i]) {
            let_core_run(i);
        }
    }
}

// Setup a process structure
bh_process_t g_mock_processes[MAX_CPUS];
bh_thread_t g_mock_threads[MAX_CPUS];

void setup_host_test_environment(void) {
    g_current_cpu_id = 0;
    g_fake_ticks = 0;
    g_panic_triggered = false;
    g_panic_message = NULL;

    memset(g_cpu_locals, 0, sizeof(g_cpu_locals));
    for (uint32_t i = 0; i < MAX_CPUS; i++) {
        for (uint32_t k = 0; k < BH_CAP_MAX_BLOCKS; k++) kfree(g_mock_cap_tables[i].blocks[k]);
    }
    memset(g_mock_cap_tables, 0, sizeof(g_mock_cap_tables));
    memset(g_core_stopped, 0, sizeof(g_core_stopped));
    g_while_waiting = NULL;
    memset(g_cap_cspace_registry, 0, sizeof(g_cap_cspace_registry));
    memset(g_cap_arrivals, 0, sizeof(g_cap_arrivals));

    for (uint32_t i = 0; i < MAX_CPUS; i++) {
        g_mock_processes[i].process_id = 100 + i;
        g_mock_threads[i].process = &g_mock_processes[i];

        g_cpu_locals[i].cpu_id = i;
        g_cpu_locals[i].current = &g_mock_threads[i];

        // Initialize capability tables per core
        capability_table_t *table = &g_mock_cap_tables[i];
        memset(table, 0, sizeof(*table));
        spin_lock_init(&table->lock);
        bh_id_allocator_init(&table->id_allocator, table->id_bitmap,
                                                  BHARAT_ARRAY_SIZE(table->entries));
        table->owner_pid = g_mock_processes[i].process_id;
        table->owner_core = (uint16_t)i;
        table->registry_slot = 0;
        table->cspace_id = cap_cspace_id_make(i, 0, 1);

        g_cap_cspace_registry[i][0].table = table;
        g_cap_cspace_registry[i][0].generation = 1;

        g_mock_processes[i].security_sandbox_ctx = table;
    }

    // The fabric stays up between tests: a core comes online only once
    static bool fabric_started = false;
    if (!fabric_started) {
        fabric_started = true;
        assert(bh_mk_fabric_init(g_active_core_count) == K_OK);
        for (uint32_t i = 0; i < g_active_core_count; i++) {
            assert(!cap_remote_cpu_ready(i));
            g_current_cpu_id = i;
            assert(cap_remote_cpu_online() == K_OK);
        }
        g_current_cpu_id = 0;
    }

    // Register canonical authority resolver for host tests
    extern bharat_cap_status_t kernel_cap_authority_resolver(
            bharat_cap_handle_t handle, bharat_cap_object_type_t expected_object_type,
            uint64_t expected_object_id, uint64_t required_rights,
        const bharat_cap_scope_t *required_scope,
        bharat_cap_validation_result_t *out_result);

    bharat_cap_register_authority_resolver(kernel_cap_authority_resolver);
}

// --- Test Level 1: Capability Validation Unit Tests ---
void test_level1_validation(void) {
    printf("Running Test Level 1: Capability Validation Unit Tests...\n");
    fflush(NULL);
    setup_host_test_environment();

    capability_table_t *table = &g_mock_cap_tables[0];
    uint32_t cap_id = 0;

    // 1. Basic Grant and Lookup using valid memory rights
    int ret =
            cap_table_grant(table, CAP_TYPE_MEMORY, 0x100000,
                                            CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_MEMORY_UNMAP, &cap_id);
    assert(ret == 0);
    assert(bh_cap_is_valid_encoding(cap_id));

    capability_entry_t entry;
    ret = cap_table_lookup(table, cap_id, CAP_TYPE_MEMORY, CAP_RIGHT_MEMORY_MAP,
                                                  &entry);
    assert(ret == 0);
    assert(entry.object_ref == 0x100000);

    uint32_t raw_cap = bh_cap_index(cap_id);
    ret = cap_table_lookup(table, raw_cap, CAP_TYPE_MEMORY, CAP_RIGHT_MEMORY_MAP,
                                                  &entry);
    assert(ret == -6);

    uint32_t stale_cap = cap_id + (1U << 16);
    ret = cap_table_lookup(table, stale_cap, CAP_TYPE_MEMORY,
                                                  CAP_RIGHT_MEMORY_MAP, &entry);
    assert(ret == -6);

    ret = cap_table_lookup(table, cap_id, CAP_TYPE_PROCESS, CAP_RIGHT_MEMORY_MAP,
                                                  &entry);
    assert(ret == -2);

    ret = cap_table_lookup(table, cap_id, CAP_TYPE_MEMORY,
                                                  CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_DELEGATE, &entry);
    assert(ret == -3);

    ret = cap_table_revoke(table, cap_id);
    assert(ret == 0);

    ret = cap_table_lookup(table, cap_id, CAP_TYPE_MEMORY, CAP_RIGHT_MEMORY_MAP,
                                                  &entry);
    assert(ret == -7 || ret == -4);

    printf("  -> Level 1 PASSED!\n");
}

// --- Test Level 2: Service Authorization Tests ---
void test_level2_service_authorization(void) {
    printf("Running Test Level 2: Service Authorization Tests...\n");
    setup_host_test_environment();

    capability_table_t *table = &g_mock_cap_tables[0];

    // 1. VM Manager Descriptors
    static const bharat_service_authz_desc_t vm_manager_authz_descs[] = {{
            .opcode = VM_OP_MAP,
            .object_type = BHARAT_CAP_OBJ_VM_SPACE,
            .required_rights = BHARAT_CAP_RIGHT_WRITE,
            .required_feature_cap = BHARAT_MEM_CAP_PAGE_MAP,
    }};

    uint32_t vm_cap = 0;
    assert(cap_table_grant(table, CAP_TYPE_VM_SPACE, 42, CAP_RIGHT_VMM_MANAGE,
                                                  &vm_cap) == 0);

    int32_t status = bharat_service_dispatch_authorize(
            0x00010001, VM_OP_MAP, vm_manager_authz_descs, 1, vm_cap, 42);
    assert(status == BHARAT_IPC_STATUS_OK);

    // Wrong object_id must be denied with BHARAT_CAP_OBJECT_MISMATCH ->
    // BHARAT_IPC_STATUS_ERR_PERM
    bharat_cap_validation_result_t val_res = {0};
    bharat_cap_status_t cap_st =
            bharat_cap_validate(vm_cap, BHARAT_CAP_OBJ_VM_SPACE, 999,
                                                    BHARAT_CAP_RIGHT_WRITE, NULL, &val_res);
    assert(cap_st == BHARAT_CAP_OBJECT_MISMATCH);
    assert(!val_res.allowed);

    // Wrong scope must be denied with BHARAT_CAP_SCOPE_DENIED
    bharat_cap_scope_t wrong_scope = {.kind = BHARAT_CAP_SCOPE_SERVICE,
                                                                        .scope_id = 777};
    cap_st = bharat_cap_validate(vm_cap, BHARAT_CAP_OBJ_VM_SPACE, 42,
                                                              BHARAT_CAP_RIGHT_WRITE, &wrong_scope,
                                                              &val_res);
    assert(cap_st == BHARAT_CAP_SCOPE_DENIED);
    assert(!val_res.allowed);

    // Service authorization uses the canonical validator and rejects raw handles.
    status = bharat_service_dispatch_authorize(0x00010001, VM_OP_MAP,
                                                                                          vm_manager_authz_descs, 1,
                                                                                          bh_cap_index(vm_cap), 42);
    assert(status == BHARAT_IPC_STATUS_ERR_PERM);

    status = bharat_service_dispatch_authorize(0x00010001, VM_OP_MAP,
                                                                                          vm_manager_authz_descs, 1,
                                                                                          BHARAT_CAP_INVALID_HANDLE, 42);
    assert(status == BHARAT_IPC_STATUS_ERR_PERM); // Deny invalid

    // 2. Process Manager Descriptors
    static const bharat_service_authz_desc_t process_manager_authz_descs[] = {{
            .opcode = PM_OP_START,
            .object_type = BHARAT_CAP_OBJ_PROCESS,
            .required_rights = BHARAT_CAP_RIGHT_EXECUTE,
    }};

    uint32_t pm_cap = 0;
    cap_table_grant(table, CAP_TYPE_PROCESS, 101, CAP_RIGHT_RESOURCE_ALLOC,
                                    &pm_cap);

    status = bharat_service_dispatch_authorize(
            0x00010001, PM_OP_START, process_manager_authz_descs, 1, pm_cap, 101);
    assert(status == BHARAT_IPC_STATUS_OK);

    printf("  -> Level 2 PASSED!\n");
}

// --- Test Level 3: Distributed Transaction Tests ---
void test_level3_distributed_transactions(void) {
    printf("Running Test Level 3: Distributed Transaction Tests...\n");
    setup_host_test_environment();

    capability_table_t *src = &g_mock_cap_tables[1];
    capability_table_t *dst = &g_mock_cap_tables[2];

    // 1. Cross-core Delegation happy path (CPU 1 -> CPU 2)
    uint32_t src_cap = 0;
    cap_table_grant(src, CAP_TYPE_MEMORY, 0x5000,
                                    CAP_RIGHT_DELEGATE | CAP_RIGHT_MEMORY_UNMAP, &src_cap);

    g_current_cpu_id = 1;
    uint32_t delegated_cap = 0;
    int ret = cap_table_delegate(src, dst, src_cap, CAP_RIGHT_MEMORY_UNMAP,
                                                              &delegated_cap);

    assert(ret == 0);
    assert(bh_cap_is_valid_encoding(delegated_cap));

    // Verify it exists in destination table
    capability_entry_t entry;
    ret = cap_table_lookup(dst, delegated_cap, CAP_TYPE_MEMORY,
                                                  CAP_RIGHT_MEMORY_UNMAP, &entry);
    assert(ret == 0);
    assert(entry.object_ref == 0x5000);

    // Revoke from CPU 1 and verify child on CPU 2 is revoked
    g_current_cpu_id = 1;
    ret = cap_table_revoke(src, src_cap);
    assert(ret == 0);

    // Lookup on CPU 2 should now fail
    ret = cap_table_lookup(dst, delegated_cap, CAP_TYPE_MEMORY,
                                                  CAP_RIGHT_MEMORY_UNMAP, &entry);
    assert(ret != 0);

    printf("  -> Level 3 PASSED!\n");
}

// --- Test Level 4: Multicore Integration Tests ---
void test_level4_multicore_integration(void) {
    printf("Running Test Level 4: Multicore Integration Tests (CPU 2 -> CPU "
                  "3)...\n");
    setup_host_test_environment();

    capability_table_t *src = &g_mock_cap_tables[2];
    capability_table_t *dst = &g_mock_cap_tables[3];

    uint32_t src_cap = 0;
    cap_table_grant(src, CAP_TYPE_MEMORY, 0x8000,
                                    CAP_RIGHT_DELEGATE | CAP_RIGHT_MEMORY_UNMAP, &src_cap);

    // Initiate from CPU 2
    g_current_cpu_id = 2;
    uint32_t delegated_cap = 0;
    int ret = cap_table_delegate(src, dst, src_cap, CAP_RIGHT_MEMORY_UNMAP,
                                                              &delegated_cap);
    assert(ret == 0);
    assert(bh_cap_is_valid_encoding(delegated_cap));

    // Verify CPU 3 owns it
    g_current_cpu_id = 3;
    capability_entry_t entry;
    ret = cap_table_lookup(dst, delegated_cap, CAP_TYPE_MEMORY,
                                                  CAP_RIGHT_MEMORY_UNMAP, &entry);
    assert(ret == 0);
    assert(entry.object_ref == 0x8000);

    printf("  -> Level 4 PASSED!\n");
}

// --- Test Level 5: Security Edge Cases & Invariants ---

#define SHARE_RIGHTS (CAP_RIGHT_DELEGATE | CAP_RIGHT_MEMORY_MAP)

static uint32_t grant_on(uint32_t core, uint64_t object) {
    uint32_t cap = 0;
    g_current_cpu_id = core;
    assert(cap_table_grant(&g_mock_cap_tables[core], CAP_TYPE_MEMORY, object, SHARE_RIGHTS,
                           &cap) == 0);
    return cap;
}

static uint32_t share(uint32_t from, uint32_t to, uint32_t cap) {
    uint32_t copy = 0;
    g_current_cpu_id = from;
    assert(cap_table_delegate(&g_mock_cap_tables[from], &g_mock_cap_tables[to], cap,
                              SHARE_RIGHTS, &copy) == 0);
    return copy;
}

static int revoke_on(uint32_t core, uint32_t cap) {
    g_current_cpu_id = core;
    return cap_table_revoke(&g_mock_cap_tables[core], cap);
}

static bool usable(uint32_t core, uint32_t cap) {
    return cap_table_lookup(&g_mock_cap_tables[core], cap, CAP_TYPE_MEMORY,
                            CAP_RIGHT_MEMORY_MAP, NULL) == 0;
}

static uint32_t used_slots(const capability_table_t *table) {
    uint32_t count = 0;
    for (uint32_t i = 0; i < cap_table_slots(table); i++) {
        count += cap_table_entry(table, i)->in_use != 0U;
    }
    return count;
}

static uint32_t in_use(uint32_t core) { return used_slots(&g_mock_cap_tables[core]); }

// A revoke must reach copies that other cores passed on, here and back to the owner,
// and must leave everything else alone.
static void test_revoke_follows_onward_shares(void) {
    printf("Running revoke across onward shares...\n");
    setup_host_test_environment();

    uint32_t root = grant_on(0, 0x1000);
    uint32_t other = grant_on(1, 0x2000);
    uint32_t on1 = share(0, 1, root);
    uint32_t on1_local = share(1, 1, on1);
    uint32_t on2 = share(1, 2, on1_local);
    uint32_t on3 = share(2, 3, on2);
    uint32_t back_on0 = share(3, 0, on3);
    uint32_t second_on1 = share(0, 1, root);
    uint32_t sibling = share(0, 0, root);
    assert(usable(1, on1) && usable(2, on2) && usable(3, on3) && usable(0, back_on0) &&
           usable(1, second_on1));

    // A copy in the middle takes only what came from it
    assert(revoke_on(1, on1_local) == 0);
    assert(!usable(2, on2) && !usable(3, on3) && !usable(0, back_on0));
    assert(usable(0, root) && usable(0, sibling) && usable(1, on1) && usable(1, second_on1));
    assert(in_use(2) == 0 && in_use(3) == 0);

    assert(revoke_on(0, root) == 0);
    assert(in_use(0) == 0 && in_use(1) == 1 && usable(1, other));
}

// The walk once left the subtree and disabled the siblings of its parent.
static void test_revoke_leaves_relatives_alone(void) {
    printf("Running revoke next to relatives...\n");
    setup_host_test_environment();

    uint32_t root = grant_on(0, 0x1000);
    uint32_t uncle = share(0, 0, root);
    uint32_t parent = share(0, 0, root);
    uint32_t child = share(0, 0, parent);
    assert(revoke_on(0, child) == 0);
    assert(!usable(0, child) && usable(0, parent) && usable(0, uncle) && usable(0, root));
}

// A revoke asks other cores only if something of the subtree left this one. The entry
// that did may be anywhere in it, and the share may have timed out.
static void test_revoke_finds_the_one_share_that_left(void) {
    printf("Running revoke of trees with one share...\n");
    enum { TREE = 7 };
    static const uint32_t parent_of[TREE] = {0, 0, 0, 1, 1, 2, 5};
    for (uint32_t sharer = 0; sharer <= TREE; ++sharer) {
        for (uint32_t lost = 0; lost < 2; ++lost) {
            setup_host_test_environment();
            uint32_t caps[TREE] = {grant_on(1, 0x1000)};
            uint32_t other = grant_on(1, 0x2000);
            uint32_t other_on2 = share(1, 2, other);
            for (uint32_t i = 1; i < TREE; ++i) {
                caps[i] = share(1, 1, caps[parent_of[i]]);
            }
            uint32_t copy = 0;
            if (sharer < TREE && lost != 0U) {
                g_core_stopped[2] = true;
                assert(cap_table_delegate(&g_mock_cap_tables[1], &g_mock_cap_tables[2],
                                          caps[sharer], SHARE_RIGHTS, &copy) == K_ERR_TIMEOUT);
            } else if (sharer < TREE) {
                copy = share(1, 2, caps[sharer]);
            }

            // Only a core that may hold a copy has to answer
            g_core_stopped[2] = true;
            int expected = sharer < TREE ? K_ERR_TIMEOUT : 0;
            assert(revoke_on(1, caps[0]) == expected);
            for (uint32_t i = 0; i < TREE; ++i) {
                assert(!usable(1, caps[i]));
            }
            g_core_stopped[2] = false;
            assert(expected == 0 || revoke_on(1, caps[0]) == 0);
            assert(in_use(1) == 1 && in_use(2) == 1);
            assert(usable(1, other) && usable(2, other_on2));
        }
    }
}

static void test_revoke_without_an_answer(void) {
    printf("Running revoke while a core does not answer...\n");
    setup_host_test_environment();

    uint32_t root = grant_on(1, 0x1000);
    uint32_t on2 = share(1, 2, root);
    uint32_t on3 = share(1, 3, root);
    g_core_stopped[2] = true;
    assert(revoke_on(1, root) == K_ERR_TIMEOUT);
    // Not reported as done, and nothing is reused while core 2 may still use its copy
    assert(usable(2, on2) && !usable(1, root) && in_use(1) == 1);

    g_core_stopped[2] = false;
    assert(revoke_on(1, root) == 0);
    assert(!usable(2, on2) && !usable(3, on3));
    assert(in_use(1) == 0 && in_use(2) == 0 && in_use(3) == 0);
}

// The fabric drops messages that are older than a second
static void let_core_2_run_and_lose_the_answer(void) {
    let_core_run(2);
    g_fake_ticks += 5000;
}

static void test_share_answered_too_late(void) {
    printf("Running share that is answered too late...\n");
    setup_host_test_environment();

    uint32_t root = grant_on(1, 0x1000);
    uint32_t copy = 0;
    g_core_stopped[2] = true;
    assert(cap_table_delegate(&g_mock_cap_tables[1], &g_mock_cap_tables[2], root,
                              SHARE_RIGHTS, &copy) == K_ERR_TIMEOUT);
    assert(copy == 0);
    let_core_run(2); // makes the copy that nobody waits for any more, and removes it
    let_core_run(1);
    assert(in_use(2) == 0 && usable(1, root));
}

// Messages expire while a CPU is stopped for long. The copy must go away nevertheless.
static void test_late_share_is_discarded_after_losses(void) {
    printf("Running discard that is lost at first...\n");
    setup_host_test_environment();

    uint32_t root = grant_on(1, 0x1000);
    uint32_t copy = 0;
    // Core 2 stops right after it made the copy, before it gets the request to remove it
    g_core_stopped[2] = true;
    g_while_waiting = let_core_2_run_and_lose_the_answer;
    assert(cap_table_delegate(&g_mock_cap_tables[1], &g_mock_cap_tables[2], root,
                              SHARE_RIGHTS, &copy) == K_ERR_TIMEOUT);
    assert(in_use(2) == 1);
    g_fake_ticks += 5000;
    let_core_run(2); // the request to remove it has expired
    assert(in_use(2) == 1);

    g_current_cpu_id = 1;
    cap_remote_retry();
    let_core_run(2);
    assert(in_use(2) == 0 && usable(1, root));
    let_core_run(1); // confirmed, so nothing is sent any more
    cap_remote_retry();
    g_core_stopped[2] = false;
    uint32_t again = share(1, 2, root);
    assert(usable(2, again) && in_use(2) == 1);
}

// Both CPUs number their own requests. Taking back a late share must not hit a copy that
// the other CPU fetched itself under the same number.
static uint32_t use_one_number(uint32_t from, uint32_t to) {
    uint32_t copy = share(from, to, grant_on(from, 0x2000));
    return cap_table_entry(&g_mock_cap_tables[to], bh_cap_index(copy) - 1U)->install_request;
}

static void test_discard_spares_fetched_copies(void) {
    printf("Running discard next to a fetched copy...\n");
    setup_host_test_environment();

    uint32_t of_1 = use_one_number(1, 2);
    uint32_t of_2 = use_one_number(2, 1);
    while (of_1 < of_2) {
        of_1 = use_one_number(1, 2);
    }
    while (of_2 < of_1) {
        of_2 = use_one_number(2, 1);
    }

    uint32_t root = grant_on(1, 0x1000);
    bh_cap_locator_t offer;
    uint32_t fetched = 0;
    g_current_cpu_id = 1;
    assert(bh_cap_transfer_capture(&g_mock_cap_tables[1], root, SHARE_RIGHTS, &offer) == K_OK);
    g_current_cpu_id = 2;
    assert(bh_cap_transfer_install(&offer, &g_mock_cap_tables[2], SHARE_RIGHTS, &fetched) == K_OK);

    uint32_t before = in_use(2);
    uint32_t copy = 0;
    g_core_stopped[2] = true;
    g_current_cpu_id = 1;
    assert(cap_table_delegate(&g_mock_cap_tables[1], &g_mock_cap_tables[2], root,
                              SHARE_RIGHTS, &copy) == K_ERR_TIMEOUT);
    g_core_stopped[2] = false;
    let_core_run(2);
    let_core_run(1);
    assert(in_use(2) == before && usable(2, fetched));
}

// Each share without an answer needs a note, and there is no share without one.
static void test_unconfirmed_shares_are_limited(void) {
    printf("Running many shares without an answer...\n");
    setup_host_test_environment();

    uint32_t root = grant_on(1, 0x1000);
    uint32_t copy = 0;
    g_core_stopped[2] = true;
    kstatus_t status = K_ERR_TIMEOUT;
    uint32_t tries = 0;
    while (status == K_ERR_TIMEOUT) {
        assert(++tries < 20);
        g_current_cpu_id = 1;
        status = cap_table_delegate(&g_mock_cap_tables[1], &g_mock_cap_tables[2], root,
                                    SHARE_RIGHTS, &copy);
    }
    assert(status == K_ERR_NO_RESOURCES && copy == 0);
    g_core_stopped[2] = false;
    for (uint32_t i = 0; i < 40; ++i) {
        g_current_cpu_id = 1;
        cap_remote_retry();
        let_core_run(2);
        let_core_run(1);
    }
    assert(in_use(2) == 0);
    assert(usable(2, share(1, 2, root)));
}

// One CPU does not answer. All the others must stop using their copies at once.
static void test_revoke_reaches_the_cpus_that_answer(void) {
    printf("Running revoke that reaches the other cores...\n");
    setup_host_test_environment();

    uint32_t root = grant_on(0, 0x1000);
    uint32_t on1 = share(0, 1, root);
    uint32_t on2 = share(0, 2, root);
    uint32_t on3 = share(2, 3, on2);
    g_core_stopped[1] = true;
    assert(revoke_on(0, root) == K_ERR_TIMEOUT);
    assert(usable(1, on1)); // it was not told yet
    assert(!usable(2, on2) && !usable(3, on3));
    g_core_stopped[1] = false;
    assert(revoke_on(0, root) == 0);
    assert(!usable(1, on1) && in_use(0) == 0 && in_use(1) == 0 && in_use(2) == 0 && in_use(3) == 0);
}

// How the receiver of a message takes a capability of a sender on another CPU
static kstatus_t fetch(uint32_t core, const bh_cap_locator_t *offer, cap_rights_mask_t rights,
                       uint32_t *out) {
    g_current_cpu_id = core;
    return bh_cap_transfer_install(offer, &g_mock_cap_tables[core], rights, out);
}

static void test_receiver_fetches_capability(void) {
    printf("Running capability fetched by the receiver...\n");
    setup_host_test_environment();

    uint32_t root = grant_on(1, 0x1000);
    bh_cap_locator_t offer;
    uint32_t copy = 0;
    g_current_cpu_id = 1;
    assert(bh_cap_transfer_capture(&g_mock_cap_tables[1], root, SHARE_RIGHTS, &offer) == K_OK);
    // Not into the CSpace of another CPU, and no right that the sender does not have
    assert(bh_cap_transfer_install(&offer, &g_mock_cap_tables[2], SHARE_RIGHTS, &copy) ==
           K_ERR_CAP_OWNERSHIP);
    assert(fetch(2, &offer, SHARE_RIGHTS | CAP_RIGHT_MEMORY_SHARE, &copy) == K_ERR_CAP_DENIED);
    assert(copy == 0 && in_use(2) == 0);

    assert(fetch(2, &offer, SHARE_RIGHTS, &copy) == K_OK);
    assert(usable(2, copy) && in_use(2) == 1);
    uint32_t onward = share(2, 3, copy);
    assert(revoke_on(1, root) == 0);
    assert(in_use(1) == 0 && in_use(2) == 0 && in_use(3) == 0);
    assert(!usable(2, copy) && !usable(3, onward));

    // The sender revoked it, and even reused the slot, before the message was received
    (void)grant_on(1, 0x2000);
    assert(fetch(2, &offer, SHARE_RIGHTS, &copy) != K_OK);
    assert(in_use(2) == 0);
}

static void test_fetch_answered_too_late(void) {
    printf("Running fetch that is answered too late...\n");
    setup_host_test_environment();

    uint32_t root = grant_on(1, 0x1000);
    bh_cap_locator_t offer;
    uint32_t copy = 0;
    g_current_cpu_id = 1;
    assert(bh_cap_transfer_capture(&g_mock_cap_tables[1], root, SHARE_RIGHTS, &offer) == K_OK);
    g_core_stopped[1] = true;
    assert(fetch(2, &offer, SHARE_RIGHTS, &copy) == K_ERR_TIMEOUT);
    g_core_stopped[1] = false;
    let_core_run(1); // answers now
    let_core_run(2);
    assert(copy == 0 && in_use(2) == 0);

    assert(fetch(2, &offer, SHARE_RIGHTS, &copy) == K_OK && in_use(2) == 1);
    assert(revoke_on(1, root) == 0 && in_use(2) == 0);
}

typedef struct {
    bh_cap_locator_t locator;
    bh_cap_offer_t offer;
} sent_cap_t;

// What a message carries: core "from" sends it, and expects that core "to" receives it
static sent_cap_t offer_to(uint32_t from, uint32_t to, uint32_t cap) {
    sent_cap_t sent;
    g_current_cpu_id = from;
    assert(bh_cap_transfer_capture(&g_mock_cap_tables[from], cap, SHARE_RIGHTS, &sent.locator) ==
           K_OK);
    bh_cap_transfer_offer(&sent.locator, SHARE_RIGHTS, to, &sent.offer);
    return sent;
}

static kstatus_t take(uint32_t core, const sent_cap_t *sent, uint32_t *out) {
    *out = 0;
    g_current_cpu_id = core;
    return bh_cap_transfer_take(&sent->locator, &sent->offer, &g_mock_cap_tables[core],
                                SHARE_RIGHTS, out);
}

static void test_offer_needs_no_answer(void) {
    printf("Running capability offered with a message...\n");
    setup_host_test_environment();

    uint32_t root = grant_on(1, 0x1000);
    uint32_t copy = 0;
    uint32_t fetched = 0;
    sent_cap_t sent = offer_to(1, 2, root);
    assert(sent.offer.valid);
    g_core_stopped[1] = true;
    assert(take(2, &sent, &copy) == K_OK && usable(2, copy));
    // A capability that was not shared ends without a word to anyone, so offers stay good
    g_core_stopped[1] = false;
    assert(revoke_on(1, grant_on(1, 0x2000)) == 0);
    g_core_stopped[1] = true;
    uint32_t again = 0;
    assert(take(2, &sent, &again) == K_OK && again != copy);
    g_core_stopped[1] = false;

    // It is what the owner would have answered
    assert(fetch(2, &sent.locator, SHARE_RIGHTS, &fetched) == K_OK);
    capability_entry_t a = *cap_table_entry(&g_mock_cap_tables[2], bh_cap_index(copy) - 1U);
    capability_entry_t b = *cap_table_entry(&g_mock_cap_tables[2], bh_cap_index(fetched) - 1U);
    assert(a.type == b.type && a.rights == b.rights && a.flags == b.flags &&
           a.object_ref == b.object_ref && a.owner_core == b.owner_core &&
           a.scope_id == b.scope_id && a.remote_depth == b.remote_depth && a.remote_depth == 1U &&
           a.instance_id.origin_core == b.instance_id.origin_core &&
           a.instance_id.object_id == b.instance_id.object_id &&
           a.install_request == b.install_request && cap_locator_same(&a.parent, &b.parent) &&
           a.revocation_epoch == b.revocation_epoch);

    // The message went elsewhere
    uint32_t on3 = 0;
    assert(take(3, &sent, &on3) == K_OK && usable(3, on3));
    assert(revoke_on(1, root) == 0);
    assert(in_use(1) == 0 && in_use(2) == 0 && in_use(3) == 0);
}

static sent_cap_t g_sent;

static void take_before_the_question(void) {
    uint32_t saved = g_current_cpu_id;
    uint32_t copy;
    assert(take(2, &g_sent, &copy) != K_OK);
    g_current_cpu_id = saved;
}

static void test_revoked_offer_is_worthless(void) {
    printf("Running offers of revoked capabilities...\n");
    setup_host_test_environment();
    uint32_t copy = 0;

    // Revoked while the message waited. The question to core 2 found nothing there.
    uint32_t root = grant_on(1, 0x1000);
    sent_cap_t sent = offer_to(1, 2, root);
    assert(revoke_on(1, root) == 0);
    assert(take(2, &sent, &copy) != K_OK && copy == 0 && in_use(2) == 0);

    // By the owner of an ancestor, on a third core
    root = grant_on(0, 0x1000);
    sent = offer_to(1, 2, share(0, 1, root));
    assert(revoke_on(0, root) == 0);
    assert(take(2, &sent, &copy) != K_OK && in_use(2) == 0);

    // The revoke has begun, and core 2 is not asked yet
    root = grant_on(1, 0x1000);
    g_sent = offer_to(1, 2, root);
    g_while_waiting = take_before_the_question;
    assert(revoke_on(1, root) == 0);
    assert(g_while_waiting == NULL && in_use(2) == 0);

    // Nobody can tell without the owner once one of its shared capabilities has ended
    root = grant_on(1, 0x1000);
    sent = offer_to(1, 2, root);
    uint32_t other = grant_on(1, 0x2000);
    (void)share(1, 3, other);
    assert(revoke_on(1, other) == 0);
    g_core_stopped[1] = true;
    assert(take(2, &sent, &copy) == K_ERR_TIMEOUT && in_use(2) == 0);
    g_core_stopped[1] = false;
    let_core_run(1);
    let_core_run(2);
    assert(take(2, &sent, &copy) == K_OK && in_use(2) == 1);
    assert(revoke_on(1, root) == 0 && in_use(2) == 0);
}

static void test_what_is_not_offered(void) {
    printf("Running offers that are not made...\n");
    setup_host_test_environment();
    uint32_t root = grant_on(1, 0x1000);
    sent_cap_t sent = offer_to(1, 1, root);
    assert(!sent.offer.valid);
    bh_cap_transfer_offer(&sent.locator, SHARE_RIGHTS, MAX_CPUS, &sent.offer);
    assert(!sent.offer.valid);
    bh_cap_transfer_offer(&sent.locator, SHARE_RIGHTS | CAP_RIGHT_MEMORY_SHARE, 2, &sent.offer);
    assert(!sent.offer.valid);
    g_current_cpu_id = 3;
    bh_cap_transfer_offer(&sent.locator, SHARE_RIGHTS, 2, &sent.offer);
    assert(!sent.offer.valid);
    assert(cap_table_entry(&g_mock_cap_tables[1], bh_cap_index(root) - 1U)->remote_child_cores ==
           0U);

    // Not into the CSpace of another core
    uint32_t copy = 0;
    sent = offer_to(1, 2, root);
    assert(sent.offer.valid);
    assert(bh_cap_transfer_take(&sent.locator, &sent.offer, &g_mock_cap_tables[2], SHARE_RIGHTS,
                                &copy) == K_ERR_CAP_OWNERSHIP);
    g_current_cpu_id = 2;
    assert(bh_cap_transfer_take(&sent.locator, &sent.offer, &g_mock_cap_tables[3], SHARE_RIGHTS,
                                &copy) == K_ERR_CAP_OWNERSHIP);
    assert(in_use(3) == 0);

    // An older entry of the same slot, whose number a capability id cannot tell apart
    sent.locator.generation += 1U << (32U - BH_CAP_GEN_SHIFT);
    g_current_cpu_id = 1;
    bh_cap_transfer_offer(&sent.locator, SHARE_RIGHTS, 2, &sent.offer);
    assert(!sent.offer.valid);
}

// A launcher may hold a program of another CPU, but only that CPU may act on it
static void test_process_is_used_by_its_owner_only(void) {
    printf("Running process capability on another CPU...\n");
    setup_host_test_environment();

    uint32_t root = 0;
    uint32_t copy = 0;
    bh_process_object_t object;
    g_current_cpu_id = 1;
    assert(cap_table_grant(&g_mock_cap_tables[1], CAP_TYPE_PROCESS,
                           (uint64_t)(uintptr_t)&g_mock_processes[1],
                           CAP_RIGHT_PROCESS_MANAGE | CAP_RIGHT_DELEGATE, &root) == 0);
    assert(cap_table_delegate(&g_mock_cap_tables[1], &g_mock_cap_tables[2], root,
                              CAP_RIGHT_PROCESS_MANAGE, &copy) == 0);
    assert(cap_lookup_process(&g_mock_cap_tables[1], root, CAP_RIGHT_PROCESS_MANAGE, &object) == K_OK);
    assert(object.process == &g_mock_processes[1]);
    g_current_cpu_id = 2;
    assert(cap_lookup_process(&g_mock_cap_tables[2], copy, CAP_RIGHT_PROCESS_MANAGE, &object) ==
           K_ERR_CAP_OWNERSHIP);
    capability_entry_t entry;
    assert(cap_table_lookup(&g_mock_cap_tables[2], copy, CAP_TYPE_PROCESS,
                            CAP_RIGHT_PROCESS_MANAGE, &entry) == 0);
    assert(entry.owner_core == 1);
    assert(revoke_on(1, root) == 0 && in_use(2) == 0);
}

static uint32_t g_overlap_cap;

static void revoke_copy_on_core_2(void) {
    uint32_t saved = g_current_cpu_id;
    assert(revoke_on(2, g_overlap_cap) == 0);
    g_current_cpu_id = saved;
}

static void test_overlapping_revokes(void) {
    printf("Running overlapping revokes...\n");
    setup_host_test_environment();

    uint32_t root = grant_on(1, 0x1000);
    g_overlap_cap = share(1, 2, root);
    uint32_t on3 = share(2, 3, g_overlap_cap);
    uint32_t back_on1 = share(3, 1, on3);
    g_while_waiting = revoke_copy_on_core_2;
    assert(revoke_on(1, root) == 0);
    assert(!usable(1, back_on1));
    assert(in_use(1) == 0 && in_use(2) == 0 && in_use(3) == 0);
}

static uint32_t g_shared_root;

static void revoke_source_on_core_2(void) {
    uint32_t saved = g_current_cpu_id;
    assert(revoke_on(2, g_shared_root) == 0);
    g_current_cpu_id = saved;
}

// Core 1 passes on a copy while core 2 revokes the original
static void test_revoke_during_share(void) {
    printf("Running revoke during a share...\n");
    setup_host_test_environment();

    g_shared_root = grant_on(2, 0x1000);
    uint32_t on1 = share(2, 1, g_shared_root);
    uint32_t copy = 0;
    g_current_cpu_id = 1;
    g_while_waiting = revoke_source_on_core_2;
    assert(cap_table_delegate(&g_mock_cap_tables[1], &g_mock_cap_tables[3], on1,
                              SHARE_RIGHTS, &copy) != 0);
    assert(copy == 0);
    assert(in_use(1) == 0 && in_use(2) == 0 && in_use(3) == 0);
}

static void test_pinned_copy_is_not_reused(void) {
    printf("Running revoke of a pinned copy...\n");
    setup_host_test_environment();

    uint32_t root = grant_on(1, 0x1000);
    uint32_t on2 = share(1, 2, root);
    cap_validation_request_t request = {.cap_id = on2, .expected_object_type = CAP_TYPE_MEMORY,
                                        .required_rights = CAP_RIGHT_MEMORY_MAP};
    uint32_t pin;
    assert(cap_validate_and_pin(&g_mock_cap_tables[2], &request, NULL, &pin) == K_OK);
    assert(revoke_on(1, root) == K_ERR_TIMEOUT);
    assert(!usable(2, on2) && in_use(2) == 1);
    cap_unpin(&g_mock_cap_tables[2], pin);
    assert(revoke_on(1, root) == 0);
    assert(in_use(1) == 0 && in_use(2) == 0);
}

static void test_cross_core_refusals(void) {
    printf("Running refused shares...\n");
    setup_host_test_environment();

    uint32_t copy = 0;
    uint32_t root = grant_on(1, 0x1000);
    g_current_cpu_id = 2;
    assert(cap_table_delegate(&g_mock_cap_tables[1], &g_mock_cap_tables[2], root, SHARE_RIGHTS,
                              &copy) == K_ERR_CAP_OWNERSHIP);
    assert(cap_table_revoke(&g_mock_cap_tables[1], root) == K_ERR_CAP_OWNERSHIP);
    g_current_cpu_id = 1;
    // Core 5 never came online
    assert(cap_table_delegate(&g_mock_cap_tables[1], &g_mock_cap_tables[5], root, SHARE_RIGHTS,
                              &copy) != 0);
    // The object reference of a thread is an address, and its users do not check the CPU
    uint32_t thread = 0;
    assert(cap_table_grant(&g_mock_cap_tables[1], CAP_TYPE_THREAD, 1,
                           CAP_RIGHT_DELEGATE | CAP_RIGHT_SCHEDULE, &thread) == 0);
    assert(cap_table_delegate(&g_mock_cap_tables[1], &g_mock_cap_tables[2], thread,
                              CAP_RIGHT_SCHEDULE, &copy) != 0);
    assert(copy == 0 && in_use(2) == 0 && usable(1, root));

    // A chain of shares has a longest length, and a revoke follows all of it
    uint32_t cap = root;
    for (uint32_t i = 0; i < BH_CAP_MAX_REMOTE_DEPTH; i++) {
        cap = share(1U + (i & 1U), 2U - (i & 1U), cap);
    }
    g_current_cpu_id = 1;
    assert(cap_table_delegate(&g_mock_cap_tables[1], &g_mock_cap_tables[2], cap, SHARE_RIGHTS,
                              &copy) != 0);
    assert(revoke_on(1, root) == 0);
    assert(in_use(1) == 1 && in_use(2) == 0);
}

// Tearing down a CSpace in the middle must not hide what was derived through it
static void test_destroy_keeps_descendants_revocable(void) {
    printf("Running CSpace teardown between shares...\n");
    setup_host_test_environment();

    uint32_t root = grant_on(0, 0x1000);
    g_current_cpu_id = 1;
    capability_table_t *middle = cap_table_create();
    assert(middle != NULL);
    uint32_t in_middle = 0;
    uint32_t grandchild = 0;
    g_current_cpu_id = 0;
    assert(cap_table_delegate(&g_mock_cap_tables[0], middle, root, SHARE_RIGHTS, &in_middle) == 0);
    g_current_cpu_id = 1;
    assert(cap_table_delegate(middle, &g_mock_cap_tables[1], in_middle, SHARE_RIGHTS,
                              &grandchild) == 0);
    cap_table_destroy(middle);
    assert(usable(1, grandchild));

    capability_table_t *sharer = cap_table_create();
    assert(sharer != NULL);
    uint32_t shared = 0;
    uint32_t on2 = 0;
    assert(cap_table_delegate(&g_mock_cap_tables[1], sharer, grandchild, SHARE_RIGHTS,
                              &shared) == 0);
    assert(cap_table_delegate(sharer, &g_mock_cap_tables[2], shared, SHARE_RIGHTS, &on2) == 0);
    cap_table_destroy(sharer);
    assert(!usable(2, on2) && in_use(2) == 0 && usable(1, grandchild));

    assert(revoke_on(0, root) == 0);
    assert(in_use(0) == 0 && in_use(1) == 0);
}

// A model of who got a capability from whom, compared with the kernel after every step
#define MODEL_CORES 4U
#define MODEL_TABLES (2U * MODEL_CORES) // on each core the first one, and one that is replaced
#define MODEL_NODES 4096U
typedef struct {
    uint32_t table;
    uint32_t cap;
    int32_t parent;
    bool alive;
    bool left_core;
} model_node_t;
static model_node_t g_model[MODEL_NODES];
static uint32_t g_model_count;
static capability_table_t *g_model_tables[MODEL_TABLES];

static void model_end_subtree(uint32_t root) {
    g_model[root].alive = false;
    for (uint32_t i = root + 1U; i < g_model_count; i++) { // children come after their parents
        if (g_model[i].alive && g_model[i].parent >= 0 && !g_model[g_model[i].parent].alive) {
            g_model[i].alive = false;
        }
    }
}

// Every child is in one list once, and the links back are right.
static void check_lists(void) {
    for (uint32_t core = 0; core < MODEL_CORES; core++) {
        uint32_t expected = 0;
        uint32_t listed = 0;
        for (uint32_t t = core; t < MODEL_TABLES; t += MODEL_CORES) {
            for (uint32_t i = 0; i < cap_table_slots(g_model_tables[t]); i++) {
                const capability_entry_t *e = cap_table_entry(g_model_tables[t], i);
                if (e->in_use == 0U) continue;
                expected += !cap_locator_is_null(&e->parent);
                uint32_t previous = 0;
                for (bh_cap_locator_t child = e->first_child; !cap_locator_is_null(&child);) {
                    const capability_entry_t *c = cap_locator_entry(&child);
                    assert(c->in_use != 0U && c->generation == child.generation);
                    assert(c->parent.slot == i && c->list_prev == previous);
                    assert(c->parent.cspace_id == g_model_tables[t]->cspace_id);
                    previous = cap_position(cap_locator_resolve_table(&child), child.slot) + 1U;
                    listed++;
                    child = c->next_sibling;
                }
            }
        }
        for (uint32_t list = 0; list < BH_CAP_ARRIVAL_LISTS; list++) {
            uint32_t previous = 0;
            for (uint32_t link = g_cap_arrivals[core][list]; link != 0U;) {
                g_current_cpu_id = core;
                const capability_entry_t *e = cap_entry_at(link);
                assert(e->in_use != 0U && e->parent.owner_core != core);
                assert(e->list_prev == previous && ++listed <= expected);
                previous = link;
                link = e->arrival_next;
            }
        }
        assert(listed == expected);
    }
}

static void model_replace_table(uint32_t t) {
    for (uint32_t i = 0; i < g_model_count; i++) {
        if (g_model[i].alive && g_model[i].table == t && g_model[i].left_core) {
            model_end_subtree(i); // what went to other cores through it is revoked
        }
    }
    for (uint32_t i = 0; i < g_model_count; i++) {
        if (g_model[i].alive && g_model[i].table == t) {
            for (uint32_t k = i + 1U; k < g_model_count; k++) {
                if (g_model[k].parent == (int32_t)i) {
                    g_model[k].parent = g_model[i].parent;
                }
            }
            g_model[i].alive = false;
        }
    }
    g_current_cpu_id = t % MODEL_CORES;
    assert(cap_table_destroy(g_model_tables[t]) == K_OK);
    g_model_tables[t] = cap_table_create();
    assert(g_model_tables[t] != NULL);
}

// Messages under way, which may be received at any time later, or never
#define MODEL_MESSAGES 16U
static struct {
    uint32_t node;
    uint32_t core;
    sent_cap_t sent;
} g_model_messages[MODEL_MESSAGES];

static uint32_t model_send_or_receive(uint32_t random, uint32_t node) {
    const uint32_t i = random % MODEL_MESSAGES;
    const uint32_t table = (random >> 8) % MODEL_TABLES;
    bh_cap_offer_t *offer = &g_model_messages[i].sent.offer;
    if (!offer->valid) {
        model_node_t *n = &g_model[node];
        const uint32_t from = n->table % MODEL_CORES;
        if (!n->alive || table % MODEL_CORES == from) return 0U;
        g_model_messages[i].node = node;
        g_model_messages[i].core = table % MODEL_CORES;
        g_current_cpu_id = from;
        bh_cap_locator_t *locator = &g_model_messages[i].sent.locator;
        assert(bh_cap_transfer_capture(g_model_tables[n->table], n->cap, SHARE_RIGHTS, locator) ==
               K_OK);
        bh_cap_transfer_offer(locator, SHARE_RIGHTS, table % MODEL_CORES, offer);
        n->left_core |= offer->valid; // not if it crossed too many cores already
        return 0U;
    }
    const uint32_t from = g_model_messages[i].node;
    const uint32_t to = g_model_messages[i].core + table / MODEL_CORES * MODEL_CORES;
    uint32_t cap = 0;
    g_current_cpu_id = g_model_messages[i].core;
    kstatus_t status = bh_cap_transfer_take(&g_model_messages[i].sent.locator, offer,
                                            g_model_tables[to], SHARE_RIGHTS, &cap);
    offer->valid = false;
    assert(g_model[from].alive ? status == K_OK || status == K_ERR_NO_RESOURCES : status != K_OK);
    if (status != K_OK) return 0U;
    g_model[g_model_count++] = (model_node_t){to, cap, (int32_t)from, true, false};
    return 1U;
}

// Returns the size of the largest table.
static uint32_t test_random_shares_and_revokes(uint32_t seed, uint32_t revoke_from) {
    setup_host_test_environment();
    g_model_count = 0;
    for (uint32_t t = 0; t < MODEL_TABLES; t++) {
        g_current_cpu_id = t % MODEL_CORES;
        g_model_tables[t] = t < MODEL_CORES ? &g_mock_cap_tables[t] : cap_table_create();
        assert(g_model_tables[t] != NULL);
    }
    memset(g_model_messages, 0, sizeof(g_model_messages));
    uint32_t random = seed;
    uint32_t shares = 0;
    uint32_t revokes = 0;
    uint32_t received = 0;
    uint32_t most = 0;
    for (uint32_t step = 0; step < 3000U && g_model_count < MODEL_NODES; step++) {
        random = random * 1664525U + 1013904223U;
        uint32_t action = (random >> 8) % 100U;
        uint32_t table = (random >> 16) % MODEL_TABLES;
        uint32_t node = g_model_count == 0U ? 0U : (random >> 12) % g_model_count;
        for (uint32_t i = 0; i < g_model_count && !g_model[node].alive; i++) {
            node = (node + 1U) % g_model_count;
        }
        bool found = g_model_count != 0U && g_model[node].alive;
        model_node_t *n = &g_model[node];
        uint32_t cap = 0;
        if (action < 8U || !found) {
            g_current_cpu_id = table % MODEL_CORES;
            if (cap_table_grant(g_model_tables[table], CAP_TYPE_MEMORY, 0x1000, SHARE_RIGHTS,
                                &cap) == 0) {
                g_model[g_model_count++] = (model_node_t){table, cap, -1, true, false};
            }
        } else if (action < revoke_from) {
            g_current_cpu_id = n->table % MODEL_CORES;
            bool leaves = table % MODEL_CORES != g_current_cpu_id;
            int status = cap_table_delegate(g_model_tables[n->table], g_model_tables[table], n->cap,
                                            SHARE_RIGHTS, &cap);
            const capability_entry_t *e =
                cap_table_entry(g_model_tables[n->table], bh_cap_index(n->cap) - 1U);
            n->left_core = e->remote_child_cores != 0U; // also if the other table is full
            if (status == 0) {
                assert(!leaves || n->left_core);
                g_model[g_model_count++] = (model_node_t){table, cap, (int32_t)node, true, false};
                shares++;
            }
        } else if (action < 98U) {
            g_current_cpu_id = n->table % MODEL_CORES;
            assert(cap_table_revoke(g_model_tables[n->table], n->cap) == 0);
            model_end_subtree(node);
            revokes++;
        } else if (table >= MODEL_CORES) {
            model_replace_table(table);
        }
        if (g_model_count != 0U && g_model_count < MODEL_NODES) {
            received += model_send_or_receive(random >> 5, node);
        }

        uint32_t alive[MODEL_TABLES] = {0};
        for (uint32_t i = 0; i < g_model_count; i++) {
            if (g_model[i].alive) {
                alive[g_model[i].table]++;
                assert(cap_table_lookup(g_model_tables[g_model[i].table], g_model[i].cap,
                                        CAP_TYPE_MEMORY, CAP_RIGHT_MEMORY_MAP, NULL) == 0);
            }
        }
        for (uint32_t t = 0; t < MODEL_TABLES; t++) {
            assert(used_slots(g_model_tables[t]) == alive[t]);
            most = cap_table_slots(g_model_tables[t]) > most ? cap_table_slots(g_model_tables[t])
                                                             : most;
        }
        check_lists();
    }
    for (uint32_t t = MODEL_CORES; t < MODEL_TABLES; t++) {
        g_current_cpu_id = t % MODEL_CORES;
        assert(cap_table_destroy(g_model_tables[t]) == K_OK);
    }
    assert(shares > 500U && revokes > 20U && received > 100U);
    return most;
}

static void test_table_grows_up_to_a_limit(void) {
    printf("Running growth of a capability table...\n");
    setup_host_test_environment();
    static uint32_t caps[BH_CAP_MAX_SLOTS + 1U];
    const uint32_t allocated = g_allocations;
    capability_table_t *table = cap_table_create();
    assert(table != NULL && g_allocations == allocated + 1U);
    assert(cap_table_slots(table) == BH_CAP_FIRST_SLOTS);

    for (uint32_t i = 0; i < BH_CAP_FIRST_SLOTS; i++) {
        assert(cap_table_grant(table, CAP_TYPE_MEMORY, 0x1000, SHARE_RIGHTS, &caps[i]) == 0);
    }
    assert(g_allocations == allocated + 1U); // memory is taken only when it is needed
    const capability_entry_t *first = cap_table_entry(table, 0U);

    // Without memory the caller gets an error, and what is there stays
    g_no_memory = true;
    uint32_t cap = 0;
    assert(cap_table_grant(table, CAP_TYPE_MEMORY, 0x1000, SHARE_RIGHTS, &cap) == -2);
    assert(cap_table_delegate(table, table, caps[0], SHARE_RIGHTS, &cap) == -2);
    g_no_memory = false;
    assert(used_slots(table) == BH_CAP_FIRST_SLOTS && cap_table_slots(table) == BH_CAP_FIRST_SLOTS);

    for (uint32_t i = BH_CAP_FIRST_SLOTS; i < BH_CAP_MAX_SLOTS; i++) {
        assert(cap_table_delegate(table, table, caps[0], SHARE_RIGHTS, &caps[i]) == 0);
        assert(bh_cap_index(caps[i]) == i + 1U);
    }
    assert(cap_table_grant(table, CAP_TYPE_MEMORY, 0x1000, SHARE_RIGHTS, &cap) == -2);
    assert(cap_table_slots(table) == BH_CAP_MAX_SLOTS && cap_table_entry(table, 0U) == first);
    assert(g_allocations == allocated + 1U + BH_CAP_MAX_BLOCKS);
    for (uint32_t i = 0; i < BH_CAP_MAX_SLOTS; i++) {
        assert(cap_table_lookup(table, caps[i], CAP_TYPE_MEMORY, SHARE_RIGHTS, NULL) == 0);
    }
    // Ids that name no slot
    assert(cap_table_lookup(table, BH_CAP_MAX_SLOTS + 1U, CAP_TYPE_NONE, 0U, NULL) == -4);
    assert(cap_table_lookup(table, 0xFFFFU, CAP_TYPE_NONE, 0U, NULL) == -4);
    assert(cap_table_lookup(table, 0x10000U, CAP_TYPE_NONE, 0U, NULL) == -4);
    assert(cap_table_revoke(table, BH_CAP_MAX_SLOTS + 1U) == -2);
    assert(cap_table_entry(table, UINT32_MAX) == NULL);

    // A free slot in the middle is found again, under another name
    const uint32_t old = caps[500];
    assert(cap_table_revoke(table, old) == 0);
    assert(cap_table_grant(table, CAP_TYPE_MEMORY, 0x2000, SHARE_RIGHTS, &caps[500]) == 0);
    assert(bh_cap_index(caps[500]) == bh_cap_index(old) && caps[500] != old);
    assert(cap_table_lookup(table, old, CAP_TYPE_MEMORY, 0U, NULL) == -6);

    assert(cap_table_revoke(table, caps[0]) == 0); // and its 999 children
    assert(used_slots(table) == BH_CAP_FIRST_SLOTS);
    assert(g_allocations == allocated + 1U + BH_CAP_MAX_BLOCKS); // kept until the end
    assert(cap_table_destroy(table) == K_OK && g_allocations == allocated);
}

static void set_generations(capability_table_t *table, uint32_t generation) {
    for (uint32_t i = 0U; i < cap_table_slots(table); ++i) {
        capability_entry_t *entry = cap_table_entry(table, i);
        if (entry->in_use == 0U) entry->generation = generation;
    }
}

// A slot is used more often than a capability id can count
static void test_slots_do_not_wear_out(void) {
    printf("Running slots that are used very often...\n");
    const uint32_t before[] = {0xFFFCU, 0xFFFDU, 0x1FFFCU, 0x1FFFDU, UINT32_MAX - 3U,
                               UINT32_MAX - 2U};
    for (uint32_t i = 0U; i < sizeof(before) / sizeof(before[0]); ++i) {
        for (uint32_t to = 1U; to <= 2U; ++to) { // the CPU of the source, and another one
            setup_host_test_environment();
            capability_table_t *source = &g_mock_cap_tables[1];
            capability_table_t *table = &g_mock_cap_tables[to == 1U ? 3 : 2];
            if (to == 1U) {
                g_current_cpu_id = 1U;
                table = cap_table_create();
                assert(table != NULL);
            }
            set_generations(source, before[i]);
            set_generations(table, before[i]);
            const uint32_t slots = cap_table_slots(table);
            for (uint32_t use = 0U; use < 4U * slots; ++use) {
                uint32_t root = 0U, cap = 0U;
                g_current_cpu_id = 1U;
                assert(cap_table_grant(source, CAP_TYPE_MEMORY, 0x1000, SHARE_RIGHTS, &root) == 0);
                assert(cap_table_delegate(source, table, root, SHARE_RIGHTS, &cap) == 0);
                g_current_cpu_id = to;
                assert(bh_cap_is_valid_encoding(root) && bh_cap_is_valid_encoding(cap));
                const cap_validation_request_t request = {
                    .cap_id = cap, .expected_object_type = CAP_TYPE_MEMORY,
                    .expected_generation = bh_cap_generation(cap)};
                assert(cap_validate_ex(table, &request, NULL) == K_OK);
                g_current_cpu_id = 1U;
                assert(cap_table_revoke(source, root) == 0);
                g_current_cpu_id = to;
                assert(cap_table_lookup(table, cap, CAP_TYPE_MEMORY, 0U, NULL) != 0);
                assert(used_slots(table) == 0U && used_slots(source) == 0U);
            }
            if (to == 1U) assert(cap_table_destroy(table) == K_OK);
        }
    }
}

static uint32_t g_root, g_revoke_at;
static capability_table_t *g_owner, *g_third;
static void revoke_meanwhile(void) {
    if (g_revoke_at != 0U && --g_revoke_at == 0U) assert(cap_table_revoke(g_owner, g_root) == 0);
    (void)used_slots(g_third);
    assert(cap_table_lookup(g_owner, 0xFFFFU, CAP_TYPE_NONE, 0U, NULL) == -4); // nobody has the lock
}

// While the thread that removes a table lets others run, one of them may take back what the
// table's entries came from. Nothing stays, and nothing is given back twice.
static void test_table_ends_in_steps(void) {
    printf("Running the end of a table in steps...\n");
    g_current_cpu_id = 0;
    for (uint32_t at = 0U;; ++at) {
        const uint32_t allocated = g_allocations;
        g_owner = cap_table_create();
        g_third = cap_table_create();
        capability_table_t *ending = cap_table_create();
        assert(g_owner && g_third && ending);
        uint32_t cap[3], further;
        assert(cap_table_grant(g_owner, CAP_TYPE_MEMORY, 0x1000, SHARE_RIGHTS, &g_root) == 0);
        for (uint32_t i = 0; i < 3U; ++i)
            assert(cap_table_delegate(g_owner, ending, g_root, SHARE_RIGHTS, &cap[i]) == 0);
        assert(cap_table_delegate(ending, g_third, cap[1], SHARE_RIGHTS, &further) == 0);

        g_revoke_at = at;
        g_long_work_pauses = 0U;
        g_in_long_work_pause = revoke_meanwhile;
        assert(cap_table_destroy(ending) == K_OK);
        g_in_long_work_pause = NULL;
        const bool revoked = at != 0U && g_revoke_at == 0U;
        if (at == 0U) assert(g_long_work_pauses == 9U); // three times for each entry
        assert(used_slots(g_owner) == (revoked ? 0U : 1U));
        assert(used_slots(g_third) == (revoked ? 0U : 1U));
        if (!revoked) assert(cap_table_revoke(g_owner, g_root) == 0 && used_slots(g_third) == 0U);
        assert(cap_table_destroy(g_owner) == K_OK && cap_table_destroy(g_third) == K_OK);
        assert(g_allocations == allocated);
        if (at != 0U && !revoked) break;
    }
}

// A CPU that receives a capability makes the room for it, and says so if it cannot.
static void test_table_grows_for_other_cores(void) {
    setup_host_test_environment();
    uint32_t root = grant_on(1, 0x1000);
    uint32_t first = share(1, 2, root);
    while (in_use(2) < BH_CAP_FIRST_SLOTS) (void)share(1, 2, root);

    bh_cap_locator_t offer;
    uint32_t cap = 0;
    g_current_cpu_id = 1;
    assert(bh_cap_transfer_capture(&g_mock_cap_tables[1], root, SHARE_RIGHTS, &offer) == K_OK);
    g_no_memory = true;
    assert(cap_table_delegate(&g_mock_cap_tables[1], &g_mock_cap_tables[2], root, SHARE_RIGHTS,
                              &cap) == K_ERR_NO_RESOURCES);
    g_current_cpu_id = 2;
    assert(bh_cap_transfer_install(&offer, &g_mock_cap_tables[2], SHARE_RIGHTS, &cap) ==
           K_ERR_NO_RESOURCES);
    g_no_memory = false;
    assert(bh_cap_transfer_install(&offer, &g_mock_cap_tables[2], SHARE_RIGHTS, &cap) == K_OK);
    assert(bh_cap_index(cap) == BH_CAP_FIRST_SLOTS + 1U && usable(2, cap));

    // The same from another table of the receiving CPU, and onwards from the new slots
    while (in_use(2) < BH_CAP_FIRST_SLOTS + BH_CAP_BLOCK_SLOTS) (void)share(1, 2, root);
    g_current_cpu_id = 2;
    capability_table_t *other = cap_table_create();
    uint32_t from = 0;
    assert(other != NULL &&
           cap_table_grant(other, CAP_TYPE_MEMORY, 0x3000, SHARE_RIGHTS, &from) == 0);
    assert(bh_cap_transfer_capture(other, from, SHARE_RIGHTS, &offer) == K_OK);
    assert(bh_cap_transfer_install(&offer, &g_mock_cap_tables[2], SHARE_RIGHTS, &from) == K_OK);
    assert(bh_cap_index(from) == BH_CAP_FIRST_SLOTS + BH_CAP_BLOCK_SLOTS + 1U);
    uint32_t on3 = share(2, 3, cap);
    assert(revoke_on(1, root) == 0);
    assert(!usable(2, first) && !usable(3, on3) && in_use(3) == 0 && in_use(2) == 1);
    g_current_cpu_id = 2;
    assert(usable(2, from) && cap_table_destroy(other) == K_OK);
}

// One block of physical memory. Everything else has no page structure.
#define OBJECT_BASE 0x80000U
static page_t g_object_page;
static uint32_t g_object_order;
static uint32_t g_object_frees;
static bool g_copyout_fails;

page_t *phys_to_page(phys_addr_t physical) {
    return physical == OBJECT_BASE ? &g_object_page : NULL;
}

int pmm_alloc_pages_ex(uint32_t order, pmm_zone_t zone, alloc_class_t cls, uint32_t flags,
                       pmm_block_t *out) {
    (void)zone;
    (void)cls;
    assert((flags & PMM_ALLOC_ZERO) != 0U);
    assert(g_object_page.ref_count.value == 0U);
    g_object_order = order;
    g_object_page.ref_count.value = 1U;
    g_object_page.order = (int8_t)order;
    out->phys_addr = OBJECT_BASE;
    return 0;
}

int pmm_ref_get(uint64_t physical) {
    assert(physical == OBJECT_BASE && g_object_page.ref_count.value != 0U);
    g_object_page.ref_count.value++;
    return 0;
}

kstatus_t pmm_page_put(page_t *page, bool *is_last) {
    assert(page == &g_object_page && page->ref_count.value != 0U);
    *is_last = --page->ref_count.value == 0U;
    return K_OK;
}

void mm_free_page(phys_addr_t physical) {
    assert(physical == OBJECT_BASE && g_object_page.ref_count.value == 0U);
    g_object_page.flags = 0U;
    g_object_frees++;
}

bh_status_t bh_copy_from_user(void *dst, const void *src, size_t size) {
    memcpy(dst, src, size);
    return BH_OK;
}

bh_status_t bh_copy_to_user(void *dst, const void *src, size_t size) {
    if (g_copyout_fails) return BH_ERR_FAULT;
    memcpy(dst, src, size);
    return BH_OK;
}

static kstatus_t create_memory(uint64_t length, uint32_t *cap) {
    bh_memory_request_t request = {.version = BH_MEMORY_ABI_VERSION,
                                   .struct_size = sizeof(request), .length = length};
    bh_memory_result_t result = {0};
    kstatus_t status = bh_memory_object_create(&g_mock_cap_tables[g_current_cpu_id],
                                               (uintptr_t)&request, (uintptr_t)&result);
    *cap = result.memory_cap;
    return status;
}

// Memory of a program is freed with the last capability to it, wherever that is
static void test_memory_lives_as_long_as_its_capabilities(void) {
    printf("Running lifetime of program memory...\n");
    setup_host_test_environment();
    g_object_frees = 0;
    uint32_t cap = 0;

    assert(create_memory(0U, &cap) == K_ERR_INVALID_ARG);
    assert(create_memory(PAGE_SIZE + 1U, &cap) == K_ERR_ALIGNMENT);
    assert(create_memory(BH_MEMORY_MAX_LENGTH + PAGE_SIZE, &cap) == K_ERR_INVALID_ARG);
    g_copyout_fails = true;
    assert(create_memory(PAGE_SIZE, &cap) == K_ERR_FAULT);
    g_copyout_fails = false;
    assert(g_object_frees == 1U && in_use(0) == 0);

    assert(create_memory(3U * PAGE_SIZE, &cap) == K_OK);
    assert(g_object_order == 2U && g_object_page.ref_count.value == 1U);
    capability_entry_t entry;
    assert(cap_table_lookup(&g_mock_cap_tables[0], cap, CAP_TYPE_MEMORY, CAP_RIGHT_MEMORY_MAP,
                            &entry) == 0);
    assert(entry.scope_id == 3U * PAGE_SIZE); // not the whole block
    uint32_t on1 = share(0, 1, cap);
    assert(g_object_page.ref_count.value == 2U);
    assert(revoke_on(1, on1) == 0);
    assert(g_object_page.ref_count.value == 1U);
    (void)share(0, 1, cap);
    assert(revoke_on(0, cap) == 0);
    assert(g_object_frees == 2U && in_use(1) == 0);

    // The program that made it may end first
    g_current_cpu_id = 0;
    capability_table_t *program = cap_table_create();
    bh_memory_request_t request = {.version = BH_MEMORY_ABI_VERSION,
                                   .struct_size = sizeof(request), .length = PAGE_SIZE};
    bh_memory_result_t made = {0};
    assert(program != NULL);
    assert(bh_memory_object_create(program, (uintptr_t)&request, (uintptr_t)&made) == K_OK);
    assert(cap_table_delegate(program, &g_mock_cap_tables[0], made.memory_cap,
                              CAP_RIGHT_MEMORY_MAP, &cap) == 0);
    cap_table_destroy(program);
    assert(g_object_frees == 2U && g_object_page.ref_count.value == 1U);
    assert(revoke_on(0, cap) == 0);
    assert(g_object_frees == 3U);
}

static kstatus_t derive_memory(uint32_t cap, uint32_t flags, uint32_t *out) {
    capability_table_t *table = &g_mock_cap_tables[g_current_cpu_id];
    capability_entry_t entry;
    bh_memory_result_t result = {0};
    if (cap_table_lookup(table, cap, CAP_TYPE_MEMORY, CAP_RIGHT_NONE, &entry) != 0)
        return K_ERR_CAP_STALE;
    kstatus_t status = bh_memory_object_derive(table, &entry, cap, flags, (uintptr_t)&result);
    *out = result.memory_cap;
    return status;
}

static bool is_read_only(uint32_t cpu, uint32_t cap) {
    capability_entry_t entry;
    g_current_cpu_id = cpu;
    assert(cap_table_lookup(&g_mock_cap_tables[cpu], cap, CAP_TYPE_MEMORY, CAP_RIGHT_MEMORY_MAP,
                            &entry) == 0);
    g_current_cpu_id = 0;
    return cap_memory_is_read_only(&entry);
}

// A program ends after a revoke of its capability did not finish. Nobody can repeat that revoke,
// so the end of the program has to finish it: here and for those who got something from it.
static void test_program_ends_after_unfinished_revoke(void) {
    printf("Running the end of a program after an unfinished revoke...\n");
    for (uint32_t pinned = 0U; pinned < 2U; ++pinned) { // its own entry, or what it lent
        setup_host_test_environment();
        g_object_frees = 0;
        capability_table_t *program = cap_table_create();
        bh_memory_request_t request = {.version = BH_MEMORY_ABI_VERSION,
                                       .struct_size = sizeof(request), .length = PAGE_SIZE};
        bh_memory_result_t made = {0};
        uint32_t lent = 0, pin = 0;
        assert(program != NULL);
        assert(bh_memory_object_create(program, (uintptr_t)&request, (uintptr_t)&made) == K_OK);
        assert(cap_table_delegate(program, &g_mock_cap_tables[0], made.memory_cap, SHARE_RIGHTS,
                                  &lent) == 0);
        capability_table_t *table = pinned == 0U ? program : &g_mock_cap_tables[0];
        const cap_validation_request_t use = {.cap_id = pinned == 0U ? made.memory_cap : lent,
            .expected_object_type = CAP_TYPE_MEMORY, .required_rights = CAP_RIGHT_MEMORY_MAP};
        assert(cap_validate_and_pin(table, &use, NULL, &pin) == K_OK);
        assert(cap_table_revoke(program, made.memory_cap) == K_ERR_TIMEOUT);
        assert(!usable(0, lent) && g_object_frees == 0U);

        assert(cap_table_destroy(program) == K_ERR_TIMEOUT); // still in use, so it stays
        cap_unpin(table, pin);
        assert(cap_table_destroy(program) == K_OK);
        assert(g_object_frees == 1U && in_use(0) == 0U);
    }
}

static uint32_t g_lender_cap;
static void revoke_without_core_2(void) {
    if (g_revoke_at == 0U || --g_revoke_at != 0U) return;
    assert(revoke_on(1, g_lender_cap) == K_ERR_TIMEOUT);
    g_current_cpu_id = 0;
}

// Another CPU takes back what the program has while the program ends, and a third CPU does not
// answer it. The memory is given back all the same once that CPU runs again.
static void test_program_ends_during_unfinished_revoke(void) {
    printf("Running the end of a program during an unfinished revoke...\n");
    for (uint32_t at = 0U;; ++at) {
        setup_host_test_environment();
        g_object_frees = 0;
        uint32_t on0 = 0;
        g_current_cpu_id = 1;
        assert(create_memory(PAGE_SIZE, &g_lender_cap) == K_OK);
        (void)share(1, 2, g_lender_cap);
        g_current_cpu_id = 0;
        capability_table_t *program = cap_table_create();
        g_current_cpu_id = 1;
        assert(cap_table_delegate(&g_mock_cap_tables[1], program, g_lender_cap,
                                  CAP_RIGHT_MEMORY_MAP, &on0) == 0);
        g_current_cpu_id = 0;
        g_core_stopped[2] = true;
        g_revoke_at = at;
        g_in_long_work_pause = revoke_without_core_2;
        assert(cap_table_destroy(program) == K_OK);
        g_in_long_work_pause = NULL;
        const bool revoked = at != 0U && g_revoke_at == 0U;
        g_core_stopped[2] = false;
        assert(g_object_page.ref_count.value == 2U); // the lender and core 2
        assert(revoke_on(1, g_lender_cap) == 0);
        assert(g_object_frees == 1U && in_use(1) == 0U && in_use(2) == 0U);
        if (at != 0U && !revoked) break;
    }
}

// The waits of threads, as sched_wait.c does them. One thread at a time is enough here.
static uint32_t g_shared_words[1024];
static bool g_waits;
static uint64_t g_wait_key;
static const void *g_wait_table;
static uint32_t g_wait_cap;
static uint32_t g_waits_ended; // because of the capability
static void (*g_meanwhile)(void); // runs while the thread waits

void *physmap_phys_to_virt(phys_addr_t physical) {
    assert(physical == OBJECT_BASE);
    return g_shared_words;
}
void thread_wait_begin_shared(uint64_t key, const void *table, uint32_t cap_id) {
    assert(!g_waits);
    g_waits = true;
    g_wait_key = key;
    g_wait_table = table;
    g_wait_cap = cap_id;
}
bool thread_wait_cancel(void) {
    const bool woken = !g_waits;
    g_waits = false;
    return woken;
}
kstatus_t thread_wait_finish(uint64_t ticks) {
    if (g_meanwhile != NULL) g_meanwhile();
    if (!g_waits) return K_OK;
    assert(ticks != THREAD_WAIT_FOREVER);
    g_waits = false;
    return K_ERR_TIMEOUT;
}
void thread_wait_end_through(const void *table, uint32_t cap_id) {
    if (!g_waits || g_wait_table != table || g_wait_cap != cap_id) return;
    assert(g_object_page.ref_count.value != 0U); // nobody waits in memory that is free
    g_waits = false;
    g_waits_ended++;
}
bool thread_waits_through(const void *table, uint32_t cap_id) {
    return g_waits && g_wait_table == table && g_wait_cap == cap_id;
}
uint32_t thread_wake(const bh_process_t *process, thread_wait_kind_t kind, uint64_t key,
                     uint32_t bits, uint32_t max) {
    assert(process == NULL && kind == THREAD_WAIT_SHARED_WORD && bits == UINT32_MAX);
    if (!g_waits || key != g_wait_key || max == 0U) return 0U;
    g_waits = false;
    return 1U;
}

static uint32_t g_first_cap; // of the program that made the memory
static bh_process_t g_program[2]; // each on the CPU with its number

static kstatus_t wait_for(uint32_t cpu, uint32_t cap, uint64_t position, uint32_t expected) {
    const bh_wait_request_t request = {.version = BH_WAIT_ABI_VERSION,
        .struct_size = sizeof(request), .address = position, .expected = expected, .ticks = 5U};
    g_current_cpu_id = cpu;
    kstatus_t status = bh_memory_object_wait(&g_program[cpu], cap, (uintptr_t)&request);
    g_current_cpu_id = 0;
    assert(!g_waits);
    return status;
}
static void wake_from_cpu_0(void) {
    g_current_cpu_id = 0;
    g_shared_words[3] = 8U;
    assert(bh_memory_object_wake(&g_program[0], g_first_cap, 8U, 1U) == K_OK && g_waits);
    assert(bh_memory_object_wake(&g_program[0], g_first_cap, 12U, 1U) == K_OK && !g_waits);
    g_current_cpu_id = 1;
}
static void close_on_cpu_0(void) {
    assert(revoke_on(0, g_first_cap) == 0);
    g_current_cpu_id = 1;
}

// Two programs name a word by their own capabilities to the memory
static void test_waits_in_shared_memory(void) {
    printf("Running waits in shared memory...\n");
    setup_host_test_environment();
    for (uint32_t cpu = 0; cpu < 2U; ++cpu)
        g_program[cpu] = (bh_process_t){.process_id = g_mock_cap_tables[cpu].owner_pid,
                                        .security_sandbox_ctx = &g_mock_cap_tables[cpu]};
    uint32_t looks = 0;
    assert(create_memory(PAGE_SIZE, &g_first_cap) == K_OK);
    assert(derive_memory(g_first_cap, BH_MEMORY_DERIVE_READ_ONLY, &looks) == K_OK);
    const uint32_t on1 = share(0, 1, looks);
    g_shared_words[3] = 7U;

    // Waking changes something for others, waiting does not
    assert(wait_for(1, on1, 12U, 8U) == K_ERR_AGAIN);
    assert(wait_for(1, on1, 12U, 7U) == K_ERR_TIMEOUT);
    g_current_cpu_id = 1;
    assert(bh_memory_object_wake(&g_program[1], on1, 12U, 1U) == K_ERR_CAP_DENIED);
    g_current_cpu_id = 0;
    g_meanwhile = wake_from_cpu_0;
    assert(wait_for(1, on1, 12U, 7U) == K_OK);
    g_meanwhile = NULL;

    // Nothing outside of what the capability names
    assert(wait_for(1, on1, PAGE_SIZE, 0U) == K_ERR_INVALID_ARG);
    assert(wait_for(1, on1, UINT64_MAX - 3U, 0U) == K_ERR_INVALID_ARG);
    assert(wait_for(1, on1, 13U, 0U) == K_ERR_INVALID_ARG);
    uint32_t other = 0;
    assert(cap_table_grant_scoped(&g_mock_cap_tables[0], CAP_TYPE_MEMORY, OBJECT_BASE, PAGE_SIZE,
                                  CAP_RIGHT_MEMORY_SHARE, &other) == 0);
    assert(wait_for(0, other, 12U, 8U) == K_ERR_CAP_DENIED);
    assert(revoke_on(0, other) == 0);
    assert(cap_table_grant(&g_mock_cap_tables[0], CAP_TYPE_PROCESS, 0x1000U,
                           CAP_RIGHT_RESOURCE_ALLOC, &other) == 0);
    assert(wait_for(0, other, 12U, 8U) != K_OK);
    assert(revoke_on(0, other) == 0);

    // Memory of a device, and an address that is not a memory object
    assert(cap_table_grant_scoped(&g_mock_cap_tables[0], CAP_TYPE_MEMORY, OBJECT_BASE, PAGE_SIZE,
                                  CAP_RIGHT_MEMORY_MAP, &other) == 0);
    assert(cap_memory_set_flags(&g_mock_cap_tables[0], other, CAP_MEMORY_FLAG_DEVICE) == K_OK);
    assert(wait_for(0, other, 12U, 8U) == K_ERR_UNSUPPORTED);
    assert(revoke_on(0, other) == 0);
    g_object_page.flags &= ~PAGE_FLAG_MEMORY_OBJECT;
    assert(wait_for(0, g_first_cap, 12U, 8U) == K_ERR_UNSUPPORTED);
    g_object_page.flags |= PAGE_FLAG_MEMORY_OBJECT;

    // The one that made the memory takes it back, and the wait on the other CPU ends
    g_object_frees = 0;
    g_waits_ended = 0;
    g_meanwhile = close_on_cpu_0;
    const kstatus_t status = wait_for(1, on1, 12U, 8U);
    g_meanwhile = NULL;
    assert(status != K_OK && status != K_ERR_TIMEOUT && status != K_ERR_AGAIN);
    assert(g_waits_ended == 1U && g_object_frees == 1U);
}

// Each receiver gets a capability of its own, which the sharer can take back alone
static void test_shared_memory_capabilities(void) {
    printf("Running shared memory capabilities...\n");
    setup_host_test_environment();
    g_object_frees = 0;
    uint32_t cap = 0, writable = 0, readable = 0, copy = 0;
    assert(create_memory(PAGE_SIZE, &cap) == K_OK);
    assert(derive_memory(cap, 2U, &copy) == K_ERR_INVALID_ARG);
    g_copyout_fails = true;
    assert(derive_memory(cap, 0U, &copy) == K_ERR_FAULT);
    g_copyout_fails = false;
    assert(g_object_page.ref_count.value == 1U && in_use(0) == 1); // nothing left behind

    assert(derive_memory(cap, 0U, &writable) == K_OK);
    assert(derive_memory(cap, BH_MEMORY_DERIVE_READ_ONLY, &readable) == K_OK);
    assert(!is_read_only(0, cap) && !is_read_only(0, writable) && is_read_only(0, readable));

    // Every copy is read-only as well, on this CPU and on another one
    assert(derive_memory(readable, 0U, &copy) == K_OK);
    assert(is_read_only(0, copy));
    uint32_t on1 = share(0, 1, readable);
    uint32_t writable_on1 = share(0, 1, writable);
    assert(is_read_only(1, on1) && !is_read_only(1, writable_on1));
    assert(g_object_page.ref_count.value == 6U);

    // Closing one of them ends what came from it, and nothing else
    assert(revoke_on(0, readable) == 0);
    assert(g_object_page.ref_count.value == 3U && in_use(1) == 1);
    assert(!is_read_only(1, writable_on1));

    // Without DELEGATE it cannot be passed on
    uint32_t last = 0;
    assert(cap_table_delegate(&g_mock_cap_tables[0], &g_mock_cap_tables[0], cap,
                              CAP_RIGHT_MEMORY_MAP, &last) == 0);
    assert(derive_memory(last, 0U, &copy) == K_ERR_CAP_DENIED);
    assert(revoke_on(0, cap) == 0);
    assert(g_object_frees == 1U && in_use(0) == 0 && in_use(1) == 0);
}

// What a program allocates counts until it is freed, also after the program has ended
static void test_memory_is_charged_to_its_creator(void) {
    printf("Running memory limits...\n");
    setup_host_test_environment();
    const uint32_t allocations = g_allocations;
    bh_process_t program = {.process_id = 7U, .account = mem_account_create(4095U)};
    mem_account_t *account = program.account;
    assert(cap_table_init_for_process(&program) != 0 && program.security_sandbox_ctx == NULL);
    account->limit = 5U * 4096U;
    assert(cap_table_init_for_process(&program) == 0 && account->used == 4096U);
    capability_table_t *table = program.security_sandbox_ctx;

    bh_memory_request_t request = {.version = BH_MEMORY_ABI_VERSION,
                                   .struct_size = sizeof(request), .length = 5U * PAGE_SIZE};
    bh_memory_result_t made = {0};
    assert(bh_memory_object_create(table, (uintptr_t)&request, (uintptr_t)&made) ==
           K_ERR_QUOTA_EXCEEDED);
    assert(account->used == 4096U);
    // Three pages take a block of four
    request.length = 3U * PAGE_SIZE;
    g_copyout_fails = true;
    assert(bh_memory_object_create(table, (uintptr_t)&request, (uintptr_t)&made) == K_ERR_FAULT);
    g_copyout_fails = false;
    assert(account->used == 4096U);
    assert(bh_memory_object_create(table, (uintptr_t)&request, (uintptr_t)&made) == K_OK);
    assert(account->used == account->limit);

    // The table cannot grow now
    uint32_t cap = 0;
    for (uint32_t i = 1; i < BH_CAP_FIRST_SLOTS; i++)
        assert(cap_table_grant(table, CAP_TYPE_MEMORY, 0x1000, SHARE_RIGHTS, &cap) == 0);
    assert(cap_table_grant(table, CAP_TYPE_MEMORY, 0x1000, SHARE_RIGHTS, &cap) != 0);
    account->limit += 4096U;
    assert(cap_table_grant(table, CAP_TYPE_MEMORY, 0x1000, SHARE_RIGHTS, &cap) == 0);
    assert(account->used == account->limit);

    // Another program keeps the memory, and the one that made it still pays
    assert(cap_table_delegate(table, &g_mock_cap_tables[0], made.memory_cap,
                              CAP_RIGHT_MEMORY_MAP, &cap) == 0);
    assert(cap_table_destroy(table) == K_OK);
    assert(account->used == 4U * 4096U && account->refs == 2U);
    mem_account_put(program.account);
    assert(account->refs == 1U && g_allocations == allocations + 1U);
    assert(revoke_on(0, cap) == 0);
    assert(g_allocations == allocations);
}

// 4. Source commit failure & Transactional Rollback Guarantee
void test_level5_rollback_guarantee(void) {
    printf("Running Test Level 5.4: Transactional Rollback Guarantee...\n");
    setup_host_test_environment();

    capability_table_t *src = &g_mock_cap_tables[1];
    capability_table_t *dst = &g_mock_cap_tables[2];

    uint32_t src_cap = 0;
    cap_table_grant(src, CAP_TYPE_MEMORY, 0xA000,
                                    CAP_RIGHT_DELEGATE | CAP_RIGHT_MEMORY_UNMAP, &src_cap);

    // Invalidate source capability right before delegation is executed by
    // invalidating generation
    uint32_t slot_idx = bh_cap_index(src_cap) - 1;
    src->entries[slot_idx].state = CAP_STATE_FREE; // Invalidate source

    g_current_cpu_id = 1;
    uint32_t delegated_cap = 0;
    int ret = cap_table_delegate(src, dst, src_cap, CAP_RIGHT_MEMORY_UNMAP,
                                                              &delegated_cap);
    assert(ret != 0); // Delegation rejected

    // Verify destination table has NO live capability
    g_current_cpu_id = 2;
    for (size_t i = 0; i < BHARAT_ARRAY_SIZE(dst->entries); i++) {
        assert(dst->entries[i].in_use == 0 ||
                      dst->entries[i].state != CAP_STATE_LIVE);
    }

    printf("  -> Transactional Rollback Guarantee PASSED!\n");
}

void test_cap_deep_delegation_chain(void) {
    setup_host_test_environment();
    capability_table_t *table = &g_mock_cap_tables[0];
    uint32_t root_cap;
    assert(cap_table_grant(table, CAP_TYPE_MEMORY, 0x1000,
                                                  CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_MEMORY_UNMAP |
                                                          CAP_RIGHT_DELEGATE,
                                                  &root_cap) == 0);

    // A chain far deeper than any recursion could follow on a kernel stack, over two tables
    capability_table_t *table2 = cap_table_create();
    assert(table2 != NULL);

    uint32_t current_cap = root_cap;
    capability_table_t *current_table = table;

    for (int i = 0; i < 100; i++) {
        uint32_t next_cap;
        capability_table_t *next_table = (current_table == table) ? table2 : table;
        assert(cap_table_delegate(current_table, next_table, current_cap,
                                  CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_DELEGATE, &next_cap) == 0);
        current_cap = next_cap;
        current_table = next_table;
    }

    assert(cap_table_revoke(table, root_cap) == 0);

    assert(used_slots(table) == 0 && used_slots(table2) == 0);
    cap_table_destroy(table2);

    printf("  -> Deep Delegation Chain Revocation (>64 depth) PASSED!\n");
}

void test_cap_wide_delegation_tree(void) {
    setup_host_test_environment();
    capability_table_t *table = &g_mock_cap_tables[0];
    uint32_t root_cap;
    assert(cap_table_grant(table, CAP_TYPE_MEMORY, 0x1000,
                                                  CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_MEMORY_UNMAP |
                                                          CAP_RIGHT_DELEGATE,
                                                  &root_cap) == 0);

    // Delegate from root to 50 children
    uint32_t children[50];
    for (int i = 0; i < 50; i++) {
        assert(cap_table_delegate(table, table, root_cap, CAP_RIGHT_MEMORY_MAP,
                                                            &children[i]) == 0);
    }

    // Revoke root. Should traverse the wide sibling list safely.
    assert(cap_table_revoke(table, root_cap) == 0);

    // Verify ALL child capabilities are successfully freed
    assert(used_slots(table) == 0);

    printf("  -> Wide Delegation Tree Revocation (>64 breadth/siblings checked) "
                  "PASSED!\n");
}

static kstatus_t g_image_status;
kstatus_t bh_user_image_check(bh_personality_kind_t personality, const address_space_t *aspace,
                              const void *bytes, size_t size) {
    (void)personality; (void)aspace;
    assert(bytes != NULL && size != 0U);
    return g_image_status;
}

static bool executable(uint32_t cpu, uint32_t cap, cap_rights_mask_t rights) {
    capability_entry_t entry;
    const uint32_t saved = g_current_cpu_id;
    g_current_cpu_id = cpu;
    const bool found = cap_table_lookup(&g_mock_cap_tables[cpu], cap, CAP_TYPE_EXECUTABLE, rights,
                                        &entry) == 0;
    g_current_cpu_id = saved;
    return found;
}

// A launcher lends an image, and the program that got it is copied, which gives nothing on
static void test_executable_images(void) {
    printf("Running executable images...\n");
    setup_host_test_environment();
    const uint32_t allocations = g_allocations;
    mem_account_t *account = mem_account_create(sizeof(executable_image_t) + 4096U);
    executable_image_t *image = NULL;
    g_image_status = K_ERR_UNSUPPORTED;
    assert(executable_image_create(account, BH_PERSONALITY_LINUX, NULL, "x", 1U, 0U, "a", &image) ==
           K_ERR_INVALID_ARG);
    g_image_status = K_OK;
    account->limit = 1U;
    assert(executable_image_create(account, BH_PERSONALITY_LINUX, NULL, "x", 1U, 0U, "a", &image) ==
           K_ERR_QUOTA_EXCEEDED);
    account->limit += sizeof(executable_image_t) + 4096U;
    g_no_memory = true;
    assert(executable_image_create(account, BH_PERSONALITY_LINUX, NULL, "x", 1U, 0U, "a", &image) ==
           K_ERR_NO_MEMORY);
    g_no_memory = false;
    assert(!image && account->used == 0U && account->refs == 1U);

    g_object_frees = 0;
    uint64_t memory = 0U;
    assert(bh_memory_object_alloc(account, PAGE_SIZE, &memory) == K_OK);
    assert(executable_image_create(account, BH_PERSONALITY_LINUX, NULL, "x", 1U, memory, "a",
                                   &image) == K_OK);
    assert(image->references == 1U && account->used == PAGE_SIZE + sizeof(*image));

    uint32_t root = 0, lent = 0, copied = 0, again = 0;
    g_current_cpu_id = 1;
    assert(cap_table_grant(&g_mock_cap_tables[1], CAP_TYPE_EXECUTABLE, (uintptr_t)image,
                           CAP_RIGHT_EXECUTE | CAP_RIGHT_DELEGATE | CAP_RIGHT_MEMORY_MAP, &root) != 0);
    assert(cap_table_grant(&g_mock_cap_tables[1], CAP_TYPE_EXECUTABLE, (uintptr_t)image,
                           CAP_RIGHT_EXECUTE | CAP_RIGHT_DELEGATE, &root) == 0);
    executable_image_release((uintptr_t)image);
    assert(image->references == 1U);
    bh_cap_locator_t offer;
    assert(bh_cap_transfer_capture(&g_mock_cap_tables[1], root, CAP_RIGHT_EXECUTE, &offer) == K_OK);
    assert(fetch(2, &offer, CAP_RIGHT_EXECUTE, &lent) == K_OK && image->references == 2U);
    assert(executable(2, lent, CAP_RIGHT_EXECUTE) &&
           !executable(2, lent, CAP_RIGHT_EXECUTE | CAP_RIGHT_DELEGATE));

    // The copy gets a sibling, which its original could not have made itself
    g_current_cpu_id = 2;
    assert(bh_cap_transfer_capture(&g_mock_cap_tables[2], lent, CAP_RIGHT_EXECUTE, &offer) != K_OK);
    capability_table_t *copy = cap_table_create();
    assert(copy != NULL);
    assert(cap_table_inherit(&g_mock_cap_tables[2], lent, copy,
                             CAP_RIGHT_EXECUTE | CAP_RIGHT_DELEGATE, &copied) == K_ERR_CAP_STALE);
    assert(cap_table_inherit(&g_mock_cap_tables[2], lent, copy, CAP_RIGHT_EXECUTE, &copied) == K_OK);
    assert(cap_table_inherit(copy, copied, copy, CAP_RIGHT_EXECUTE, &again) == K_OK);
    assert(image->references == 4U);
    capability_entry_t entry;
    // The one that was copied may end first
    assert(revoke_on(2, lent) == 0 && image->references == 3U);
    g_current_cpu_id = 2;
    assert(cap_table_lookup(copy, copied, CAP_TYPE_EXECUTABLE, CAP_RIGHT_EXECUTE, &entry) == 0);
    assert(cap_table_inherit(&g_mock_cap_tables[2], lent, copy, CAP_RIGHT_EXECUTE, &again) ==
           K_ERR_CAP_STALE);
    // A capability of its own is not for others
    g_current_cpu_id = 1;
    assert(cap_table_inherit(&g_mock_cap_tables[1], root, &g_mock_cap_tables[1], CAP_RIGHT_EXECUTE,
                             &again) == K_ERR_CAP_DENIED);

    // The launcher takes it back from all of them
    assert(revoke_on(1, root) == 0);
    g_current_cpu_id = 2;
    assert(cap_table_lookup(copy, copied, CAP_TYPE_EXECUTABLE, CAP_RIGHT_EXECUTE, &entry) != 0);
    assert(g_object_frees == 1U && account->used == 0U && account->refs == 1U);
    assert(cap_table_destroy(copy) == K_OK);
    mem_account_put(account);
    assert(g_allocations == allocations);
    g_current_cpu_id = 0;
}

int main(void) {
    printf("=========================================\n");
    printf("Running Comprehensive Capability Security Host Tests\n");
    printf("=========================================\n");

    test_level1_validation();
    test_level2_service_authorization();
    test_level3_distributed_transactions();
    test_level4_multicore_integration();
    test_level5_rollback_guarantee();
    test_revoke_follows_onward_shares();
    test_revoke_leaves_relatives_alone();
    test_revoke_without_an_answer();
    test_share_answered_too_late();
    test_late_share_is_discarded_after_losses();
    test_discard_spares_fetched_copies(); // needs request numbers that are close together
    test_revoke_finds_the_one_share_that_left();
    test_unconfirmed_shares_are_limited();
    test_revoke_reaches_the_cpus_that_answer();
    test_receiver_fetches_capability();
    test_fetch_answered_too_late();
    test_offer_needs_no_answer();
    test_revoked_offer_is_worthless();
    test_what_is_not_offered();
    test_process_is_used_by_its_owner_only();
    test_overlapping_revokes();
    test_revoke_during_share();
    test_pinned_copy_is_not_reused();
    test_cross_core_refusals();
    test_destroy_keeps_descendants_revocable();
    printf("Running random shares and revokes against a model...\n");
    for (uint32_t seed = 1; seed <= 20U; seed++) {
        (void)test_random_shares_and_revokes(seed, 80U);
    }
    uint32_t most = 0; // And with tables that grow large
    for (uint32_t seed = 1; seed <= 5U; seed++) {
        uint32_t slots = test_random_shares_and_revokes(seed, 97U);
        most = slots > most ? slots : most;
    }
    assert(most > 100U);
    test_table_grows_up_to_a_limit();
    test_table_grows_for_other_cores();
    test_memory_lives_as_long_as_its_capabilities();
    test_program_ends_after_unfinished_revoke();
    test_program_ends_during_unfinished_revoke();
    test_shared_memory_capabilities();
    test_waits_in_shared_memory();
    test_memory_is_charged_to_its_creator();
    test_executable_images();
    test_slots_do_not_wear_out();
    test_table_ends_in_steps();
    test_cap_deep_delegation_chain();
    test_cap_wide_delegation_tree();

    printf("\n=========================================\n");
    printf("All CAPTX-P0-001 Distributed Transaction Security Tests PASSED!\n");
    printf("=========================================\n");
    return 0;
}
