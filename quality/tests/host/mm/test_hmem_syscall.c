#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "capability.h"
#include "hal/hal_hmem.h"
#include "kernel/status.h"
#include "mm/hmem.h"
#include "sched/sched.h"
#include "syscall/usercopy.h"
#include "trap/syscall_context.h"
#include "trap/syscall_status.h"

#define TEST_CAP_ID UINT32_C(0x00010001)

static bool g_copy_from_fails;
static bool g_copy_to_fails;
static bool g_grant_fails;
static bool g_revoke_fails;
static kstatus_t g_process_lookup_status;
static bh_process_t *g_process_target;
static uint64_t g_granted_object;
static uint32_t g_grant_calls;
static uint32_t g_revoke_calls;
static uint32_t g_pmm_alloc_calls;
static uint32_t g_pmm_free_calls;
static capability_table_t g_table;
static vm_object_t g_vm_object;

uint32_t hal_cpu_get_id(void) { return 0U; }

bh_status_t bh_copy_from_user(void *dst, const void *src, size_t size) {
    if (g_copy_from_fails) return BH_ERR_FAULT;
    memcpy(dst, src, size);
    return BH_OK;
}

bh_status_t bh_copy_to_user(void *dst, const void *src, size_t size) {
    if (g_copy_to_fails) return BH_ERR_FAULT;
    memcpy(dst, src, size);
    return BH_OK;
}

kstatus_t bh_status_to_kstatus(bh_status_t status) {
    return status == BH_OK ? K_OK : K_ERR_FAULT;
}

kstatus_t cap_lookup_process(const capability_table_t *table, uint32_t cap_id,
                             cap_rights_mask_t rights, bh_process_object_t *out) {
    assert(table == &g_table);
    assert(cap_id == TEST_CAP_ID);
    assert(rights == CAP_RIGHT_RESOURCE_ALLOC);
    if (g_process_lookup_status != K_OK) return g_process_lookup_status;
    out->pid = 2U;
    out->process = g_process_target;
    return K_OK;
}

kstatus_t cap_validate_ex(capability_table_t *table,
                          const cap_validation_request_t *request,
                          capability_entry_t *out) {
    assert(table == &g_table);
    assert(request->expected_object_type == CAP_TYPE_HMEM);
    assert(request->cap_id == TEST_CAP_ID);
    out->object_ref = g_granted_object;
    return K_OK;
}

int cap_table_grant(capability_table_t *table, cap_type_t type,
                    uint64_t object_ref, cap_rights_mask_t rights,
                    uint32_t *out_cap_id) {
    assert(table == &g_table);
    assert(type == CAP_TYPE_HMEM);
    (void)rights;
    g_grant_calls++;
    if (g_grant_fails) return -1;
    g_granted_object = object_ref;
    *out_cap_id = TEST_CAP_ID;
    return 0;
}

int cap_table_revoke(capability_table_t *table, uint32_t cap_id) {
    assert(table == &g_table && cap_id == TEST_CAP_ID);
    g_revoke_calls++;
    return g_revoke_fails ? -1 : 0;
}

int pmm_alloc_contiguous_ex(uint32_t page_count, pmm_zone_t zone,
                            alloc_class_t cls, uint32_t flags,
                            pmm_block_t *out_block) {
    (void)zone;
    (void)cls;
    (void)flags;
    g_pmm_alloc_calls++;
    void *memory = malloc((size_t)page_count * PAGE_SIZE);
    if (memory == NULL) return -1;
    out_block->phys_addr = (uint64_t)(uintptr_t)memory;
    out_block->page_count = page_count;
    out_block->order = 0U;
    out_block->flags = flags;
    out_block->alloc_class = cls;
    return 0;
}

int pmm_free_pages(const pmm_block_t *block) {
    if (block == NULL || block->phys_addr == 0U) return -1;
    g_pmm_free_calls++;
    free((void *)(uintptr_t)block->phys_addr);
    return 0;
}

void *physmap_phys_to_virt(phys_addr_t paddr) {
    return (void *)(uintptr_t)paddr;
}

vm_object_t *vm_object_create_dma(phys_addr_t paddr, size_t size,
                                  uint32_t dma_flags, uint32_t numa_node,
                                  uint32_t flags) {
    (void)paddr;
    (void)size;
    (void)dma_flags;
    (void)numa_node;
    (void)flags;
    return &g_vm_object;
}

void vm_object_release(vm_object_t *object) {
    assert(object == &g_vm_object);
}

void secure_memzero(void *ptr, size_t size) {
    memset(ptr, 0, size);
}

void *kmalloc(size_t size) { return malloc(size); }
void kfree(void *ptr) { free(ptr); }
void arch_cpu_relax(void) {}

hal_hmem_status_t hal_hmem_map_device(const hal_hmem_device_map_req_t *req,
                                      hal_hmem_device_map_result_t *out) {
    (void)req;
    out->device_address = UINT64_C(0x10000000);
    return HAL_HMEM_OK;
}

hal_hmem_status_t hal_hmem_unmap_device(const hal_hmem_device_unmap_req_t *req) {
    (void)req;
    return HAL_HMEM_OK;
}

hal_hmem_status_t hal_hmem_sync_range(uintptr_t addr, size_t length,
                                      hal_hmem_sync_direction_t direction) {
    (void)addr;
    (void)length;
    (void)direction;
    return HAL_HMEM_OK;
}

bh_operation_result_t bh_sys_hmem_create(bh_syscall_ctx_t *ctx);
bh_operation_result_t bh_sys_hmem_destroy(bh_syscall_ctx_t *ctx);

static size_t expected_charge(void) {
    return PAGE_SIZE + sizeof(bh_hmem_t) + sizeof(vm_object_t);
}

static void reset_mocks(void) {
    g_copy_from_fails = false;
    g_copy_to_fails = false;
    g_grant_fails = false;
    g_revoke_fails = false;
    g_process_lookup_status = K_OK;
    g_process_target = NULL;
    g_granted_object = 0U;
    g_grant_calls = 0U;
    g_revoke_calls = 0U;
    g_pmm_alloc_calls = 0U;
    g_pmm_free_calls = 0U;
}

static bh_hmem_create_args_t create_args(void) {
    bh_hmem_create_args_t args = {0};
    args.struct_size = sizeof(args);
    args.desc.version = BH_HMEM_DESC_VERSION_1;
    args.desc.struct_size = sizeof(args.desc);
    args.desc.size = PAGE_SIZE;
    args.desc.alignment = 64U;
    args.desc.usage_flags = BH_HMEM_USAGE_CPU_READ;
    args.desc.preferred_domain = BH_HMEM_DOMAIN_SYSTEM;
    args.rights = BH_HMEM_RIGHT_READ;
    return args;
}

static long create(bh_process_t *process, bh_hmem_create_args_t *args) {
    bh_syscall_ctx_t ctx = {.process = process};
    ctx.regs.arg[0] = (uintptr_t)args;
    return bh_sys_hmem_create(&ctx).value;
}

static void test_account_and_capability_failures_roll_back(void) {
    reset_mocks();
    mem_account_t *account = mem_account_create(expected_charge() * 2U);
    assert(account != NULL);
    bh_process_t process = {
        .process_id = 1U,
        .account = account,
        .security_sandbox_ctx = &g_table,
    };
    bh_hmem_create_args_t args = create_args();

    g_copy_from_fails = true;
    assert(create(&process, &args) == K_ERR_FAULT);
    assert(g_pmm_alloc_calls == 0U && account->used == 0U);

    g_copy_from_fails = false;
    g_grant_fails = true;
    assert(create(&process, &args) == K_ERR_NO_RESOURCES);
    assert(g_grant_calls == 1U && g_pmm_free_calls == 1U);
    assert(account->used == 0U && account->refs == 1U);

    g_grant_fails = false;
    g_copy_to_fails = true;
    assert(create(&process, &args) == K_ERR_FAULT);
    assert(g_revoke_calls == 1U && g_pmm_free_calls == 2U);
    assert(account->used == 0U && account->refs == 1U);

    g_copy_to_fails = false;
    assert(create(&process, &args) == K_OK);
    assert(args.out_handle == TEST_CAP_ID);
    assert(account->used == expected_charge());
    bh_syscall_ctx_t destroy_ctx = {.process = &process};
    destroy_ctx.regs.arg[0] = TEST_CAP_ID;
    g_revoke_fails = true;
    assert(bh_sys_hmem_destroy(&destroy_ctx).value == -1);
    assert(account->used == expected_charge());
    assert(((bh_hmem_t *)(uintptr_t)g_granted_object)->state == BH_HMEM_LIVE);
    g_revoke_fails = false;
    assert(bh_sys_hmem_destroy(&destroy_ctx).value == K_OK);
    assert(account->used == 0U);
    assert(g_revoke_calls == 3U);
    mem_account_put(account);
}

static void test_resource_capability_ownership_fails_closed(void) {
    reset_mocks();
    mem_account_t *account = mem_account_create(expected_charge() * 2U);
    assert(account != NULL);
    bh_process_t caller = {
        .process_id = 1U,
        .account = account,
        .security_sandbox_ctx = &g_table,
    };
    bh_process_t other = {.process_id = 2U};
    bh_hmem_create_args_t args = create_args();
    args.resource_cap = TEST_CAP_ID;

    g_process_lookup_status = K_ERR_CAP_STALE;
    assert(create(&caller, &args) == K_ERR_CAP_STALE);
    assert(g_pmm_alloc_calls == 0U && account->used == 0U);

    g_process_lookup_status = K_OK;
    args.resource_cap = ((uint64_t)UINT32_MAX + 1U) | TEST_CAP_ID;
    assert(create(&caller, &args) == K_ERR_CAP_INVALID);
    assert(g_pmm_alloc_calls == 0U && account->used == 0U);

    args.resource_cap = TEST_CAP_ID;
    g_process_target = &other;
    assert(create(&caller, &args) == K_ERR_UNSUPPORTED);
    assert(g_pmm_alloc_calls == 0U && account->used == 0U);

    g_process_target = &caller;
    assert(create(&caller, &args) == K_OK);
    assert(account->used == expected_charge());
    bh_syscall_ctx_t destroy_ctx = {.process = &caller};
    destroy_ctx.regs.arg[0] = TEST_CAP_ID;
    assert(bh_sys_hmem_destroy(&destroy_ctx).value == K_OK);
    assert(account->used == 0U);

    caller.account = NULL;
    args.resource_cap = 0U;
    assert(create(&caller, &args) == K_ERR_DENIED);
    assert(g_pmm_alloc_calls == 1U);
    mem_account_put(account);
}

int main(void) {
    test_account_and_capability_failures_roll_back();
    test_resource_capability_ownership_fails_closed();
    puts("host_test_hmem_syscall passed");
    return 0;
}
