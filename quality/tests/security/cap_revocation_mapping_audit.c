/* CAP-P0-004: real capability/VMM/DMA control paths; fake hardware only.
 * Each scenario runs in a fresh process and returns 1 if it saw access that
 * outlived its capability. HAL translation and the separate grant's generic IOMMU boundary
 * are fake; this does not exercise real CPU/device translation.
 */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "capability.h"
#include "mm/aspace.h"
#include "mm/dma.h"
#include "mm/dma_grant.h"
#include "mm/tlb.h"
#include "mm/hmem.h"
#include "mm/prot_domain.h"
#include "syscall/usercopy.h"
#include "trap/syscall_context.h"
#include "mm/vm_memory_cap.h"
#include "capability/cap_access.h"
#include "mm/mem_validator.h"
#include "hal/hal_mpa.h"
#include "hal/hal_dma.h"
#include "hal/iommu.h"
#include "ipc/mk_proto.h"
#include "time/ktime.h"
#include "../../../core/kernel/src/cap/cap_internal.h"

static capability_table_t tables[2];
static uint32_t cpu;
static unsigned cpu_unmaps, flushes, dma_unmaps, iommu_unmaps;
static bool cpu_mapping, device_mapping;
static int injected_map_error;
static int injected_unmap_error;
static int injected_flush_error;
static uint64_t clock_ns;
bool g_pmm_initialized = true;

uint32_t hal_cpu_get_id(void) { return cpu; }
uint64_t hal_timer_monotonic_ticks(void) { return 0; }
hal_irq_state_t hal_irq_save_disable(void) { return 0; }
void hal_irq_restore(hal_irq_state_t state) { (void)state; }
int mk_dispatch_legacy_adapter(const bh_mk_wire_message_t *message) { (void)message; return K_OK; }
/* The waiting CPU lets the other one run. Deterministic, not a concurrent SMP test. */
void arch_cpu_relax(void) {
    uint32_t waiting = cpu;
    assert(tables[0].lock.locked.value == 0);
    assert(tables[1].lock.locked.value == 0);
    cpu = 1U - waiting;
    assert(bh_mk_drain_local(8) == K_OK);
    cpu = waiting;
}
/* Answers that other CPUs sent to CPU 0 */
static unsigned answers(void) { return (unsigned)bh_mk_get_core_fabric(0)->diagnostics.rx_messages; }
void kernel_panic(const char *message) { fprintf(stderr, "%s\n", message); abort(); }
void console_log(int level, const char *format, ...) { (void)level; (void)format; }
/* Time passes only while somebody waits */
bh_kdeadline_t bh_deadline_after_ns(uint64_t ns) { return clock_ns + ns; }
bool bh_deadline_expired(bh_kdeadline_t deadline) {
    clock_ns += BH_KTIME_NS_PER_MS;
    return clock_ns >= deadline;
}
cpu_local_t g_cpu_locals[MAX_CPUS];
void *kmalloc(size_t size) { return malloc(size); }
void kfree(void *memory) { free(memory); }
capability_table_t *sched_current_cap_table(void) { return &tables[cpu]; }
bh_process_t *sched_current_process(void) { return NULL; }

static void init_tables(void) {
    for (unsigned i = 0; i < 2; i++) {
        tables[i].owner_core = i;
        tables[i].cspace_id = cap_cspace_id_make(i, 0, 1);
        tables[i].registry_slot = 0;
        spin_lock_init(&tables[i].lock);
        assert(bh_id_allocator_init(&tables[i].id_allocator, tables[i].id_bitmap,
                                   BHARAT_ARRAY_SIZE(tables[i].entries)) == K_OK);
        g_cap_cspace_registry[i][0].table = &tables[i];
    }
    assert(bh_mk_fabric_init(2) == K_OK);
    for (cpu = 0; cpu < 2; cpu++) assert(cap_remote_cpu_online() == K_OK);
    cpu = 0;
}

static int map_page(phys_addr_t root, virt_addr_t va, phys_addr_t pa, uint32_t flags) {
    (void)root; (void)va; (void)pa; (void)flags;
    cpu_mapping = true;
    return 0;
}
static int unmap_page(phys_addr_t root, virt_addr_t va, phys_addr_t *pa) {
    (void)root; (void)va; *pa = 0x4000;
    cpu_mapping = false; cpu_unmaps++;
    return 0;
}
static void flush_local(virt_addr_t va, uint16_t asid) {
    (void)va; (void)asid; flushes++;
}
static mem_protect_ops_t mpa = {.cpu_ops = {
    .map_page = map_page, .unmap_page = unmap_page, .flush_tlb_local = flush_local}};
mem_protect_ops_t *active_mem_protect = &mpa;
mem_model_t mm_get_validated_model(void) { return MEM_MODEL_MMU_FULL; }
int hal_mem_get_caps(hal_mem_caps_t *caps) { memset(caps, 0, sizeof(*caps)); return 0; }
/* Stands for the flush on every CPU */
int tlb_invalidate_all(address_space_t *as, uintptr_t va, size_t length, tlb_inv_kind_t kind) {
    (void)as; (void)va; (void)length; (void)kind;
    assert(!cpu_mapping); /* flushing before the entry is gone would be useless */
    if (injected_flush_error) return injected_flush_error;
    flushes++;
    return 0;
}
/* The CPUs of this test always answer, and no thread waits through a capability */
bool sched_cpu_is_silent(uint32_t id) { (void)id; return false; }
void thread_wait_end_through(const void *table, uint32_t cap_id) { (void)table; (void)cap_id; }
kstatus_t aspace_find_free_from(address_space_t *as, uintptr_t start, size_t length,
                                uintptr_t *out) {
    (void)as; (void)length; *out = start; return K_OK;
}
vm_region_t *aspace_lookup_region(address_space_t *as, virt_addr_t va) {
    (void)as; (void)va; return NULL;
}

int hal_dma_needs_sync(void) { return 0; }
void hal_dma_sync_for_device(hal_dma_buffer_t *buffer) { (void)buffer; }
void hal_dma_sync_for_cpu(hal_dma_buffer_t *buffer) { (void)buffer; }
int hal_dma_map_buffer(hal_dma_buffer_t *buffer) { (void)buffer; return 0; }
void hal_dma_unmap_buffer(hal_dma_buffer_t *buffer) { (void)buffer; dma_unmaps++; }
int hal_iommu_map(hal_iommu_domain_t *domain, uint64_t iova, uint64_t pa,
                  size_t length, uint64_t prot) {
    (void)domain; (void)iova; (void)pa; (void)length; (void)prot;
    device_mapping = true; /* also if it fails: a part may be mapped */
    return injected_map_error;
}
int hal_iommu_unmap(hal_iommu_domain_t *domain, uint64_t iova, size_t length) {
    (void)domain; (void)iova; (void)length; iommu_unmaps++;
    if (injected_unmap_error) return injected_unmap_error;
    device_mapping = false; return 0;
}

/* Separate grant API fault injection: this backend deliberately accepts NULL
 * domains so an ACTIVE grant can be reached. Actual iommu_map rejects NULL.
 * Therefore this scenario is an API-contract failure, not device reachability.
 */
bool iommu_available(void) { return true; }
kstatus_t iommu_map(bh_iommu_domain_t *domain, uintptr_t iova, uintptr_t pa,
                    size_t length, uint32_t flags) {
    (void)domain; (void)iova; (void)pa; (void)length; (void)flags;
    device_mapping = true; return K_OK;
}
kstatus_t iommu_unmap(bh_iommu_domain_t *domain, uintptr_t iova, size_t length) {
    (void)domain; (void)iova; (void)length; iommu_unmaps++;
    if (injected_unmap_error) return injected_unmap_error;
    device_mapping = false; return K_OK;
}

static uint32_t grant(cap_type_t type, uint64_t object, uint64_t rights) {
    uint32_t handle;
    assert(cap_table_grant(&tables[cpu], type, object, rights, &handle) == 0);
    return handle;
}

static int stale(void) {
    uint32_t parent = grant(CAP_TYPE_MEMORY, 0x4000,
                           CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_DELEGATE);
    uint32_t child;
    assert(cap_table_delegate(&tables[0], &tables[0], parent,
                             CAP_RIGHT_MEMORY_MAP, &child) == 0);
    bh_memory_object_t memory;
    assert(cap_lookup_memory(&tables[0], child, CAP_RIGHT_MEMORY_MAP, &memory) == K_OK);
    assert(cap_table_revoke(&tables[0], parent) == 0);
    assert(cap_lookup_memory(&tables[0], child, CAP_RIGHT_MEMORY_MAP, &memory) != K_OK);
    assert(cap_lookup_memory(&tables[0], parent, CAP_RIGHT_MEMORY_MAP, &memory) != K_OK);
    uint32_t replacement = 0;
    for (size_t i = 0; i < BHARAT_ARRAY_SIZE(tables[0].entries); i++) {
        replacement = grant(CAP_TYPE_MEMORY, 0x9000, CAP_RIGHT_MEMORY_MAP);
        if (bh_cap_index(parent) == bh_cap_index(replacement)) break;
    }
    assert(bh_cap_index(parent) == bh_cap_index(replacement));
    assert(parent != replacement);
    assert(cap_lookup_memory(&tables[0], parent, CAP_RIGHT_MEMORY_MAP, &memory) == K_ERR_CAP_STALE);
    assert(cap_lookup_memory(&tables[0], replacement, CAP_RIGHT_MEMORY_MAP, &memory) == K_OK);
    assert(memory.base == 0x9000);
    assert(cap_table_revoke(&tables[0], parent) != 0);
    assert(cap_lookup_memory(&tables[0], replacement, CAP_RIGHT_MEMORY_MAP, &memory) == K_OK);
    puts("PASS: stale parent/child and reused-slot authority denied");
    return 0;
}

static int remote_stale(void) {
    uint32_t parent = grant(CAP_TYPE_MEMORY, 0x4000,
                           CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_DELEGATE);
    uint32_t child;
    assert(cap_table_delegate(&tables[0], &tables[1], parent,
                             CAP_RIGHT_MEMORY_MAP, &child) == 0);
    bh_memory_object_t memory;
    cpu = 1;
    assert(cap_lookup_memory(&tables[1], child, CAP_RIGHT_MEMORY_MAP, &memory) == K_OK);
    cpu = 0;
    unsigned before = answers();
    assert(cap_table_revoke(&tables[0], parent) == 0);
    assert(answers() > before);
    cpu = 1;
    assert(cap_lookup_memory(&tables[1], child, CAP_RIGHT_MEMORY_MAP, &memory) != K_OK);
    puts("PASS: immediate remote child denied after owner ACK");
    return 0;
}

static address_space_t space = {.root_pt = 1};
#define TEST_VA 0x10000U
#define MAP_RIGHTS (CAP_RIGHT_MEMORY_MAP | CAP_RIGHT_MEMORY_UNMAP)

static void map_test_page(uint32_t handle) {
    assert(vm_memory_cap_map_page(&tables[cpu], handle, &space, TEST_VA, PAGE_USER) == K_OK);
    assert(cpu_mapping);
}

static int cpu_lifetime(void) {
    uint32_t handle = grant(CAP_TYPE_MEMORY, 0x4000, MAP_RIGHTS);
    map_test_page(handle);
    unsigned before = flushes;
    assert(cap_table_revoke(&tables[0], handle) == 0);
    printf("CPU mapping=%d unmaps=%u flushes_during_revoke=%u\n", cpu_mapping, cpu_unmaps,
           flushes - before);
    assert(vm_memory_cap_map_page(&tables[0], handle, &space, TEST_VA, PAGE_USER) != K_OK);
    return cpu_mapping || cpu_unmaps != 1 || flushes == before ? 1 : 0;
}

/* The mapping belongs to a capability derived from the revoked one, on this CPU or
 * on the other one. */
static int derived_lifetime(unsigned holder) {
    uint32_t parent = grant(CAP_TYPE_MEMORY, 0x4000, MAP_RIGHTS | CAP_RIGHT_DELEGATE);
    uint32_t child;
    assert(cap_table_delegate(&tables[0], &tables[holder], parent, MAP_RIGHTS, &child) == 0);
    cpu = holder;
    map_test_page(child);
    cpu = 0;
    assert(cap_table_revoke(&tables[0], parent) == 0);
    return cpu_mapping ? 1 : 0;
}

/* A revoke that comes between the check of the capability and the mapping */
static int in_flight(void) {
    uint32_t handle = grant(CAP_TYPE_MEMORY, 0x4000, MAP_RIGHTS);
    cap_validation_request_t request = {.cap_id = handle, .expected_object_type = CAP_TYPE_MEMORY,
                                        .required_rights = CAP_RIGHT_MEMORY_MAP};
    uint32_t slot;
    assert(cap_validate_and_pin(&tables[0], &request, NULL, &slot) == K_OK);
    /* It may not report success while the capability is in use, ... */
    if (cap_table_revoke(&tables[0], handle) == 0) return 1;
    /* ... and the mapping may not start any more */
    cap_access_t access = {.end = NULL, .object = &space, .address = TEST_VA, .length = PAGE_SIZE};
    access.end = (cap_access_end_fn)(void (*)(void))abort;
    kstatus_t begin = cap_access_begin(&tables[0], slot, &access);
    cap_unpin(&tables[0], slot);
    if (begin != K_ERR_CAP_REVOKED) return 1;
    assert(cap_table_revoke(&tables[0], handle) == 0);
    return 0;
}

/* If a CPU does not confirm the flush, the revoke fails and can be repeated */
static int cpu_retry(void) {
    uint32_t handle = grant(CAP_TYPE_MEMORY, 0x4000, MAP_RIGHTS);
    map_test_page(handle);
    injected_flush_error = -1;
    if (cap_table_revoke(&tables[0], handle) == 0) return 1;
    injected_flush_error = 0;
    unsigned before = flushes;
    assert(cap_table_revoke(&tables[0], handle) == 0);
    assert(cpu_unmaps == 1); /* the entry was already gone */
    assert(cap_table_revoke(&tables[0], handle) != 0);
    return flushes == before ? 1 : 0;
}

/* Revoking a capability leaves alone what another one mapped at the same place */
static int unmapped_before(void) {
    uint32_t first = grant(CAP_TYPE_MEMORY, 0x4000, MAP_RIGHTS);
    uint32_t second = grant(CAP_TYPE_MEMORY, 0x5000, MAP_RIGHTS);
    map_test_page(first);
    assert(vm_memory_cap_map_page(&tables[0], second, &space, TEST_VA, PAGE_USER) ==
           K_ERR_VM_ALREADY_MAPPED);
    assert(cap_access_end(&space, TEST_VA, PAGE_SIZE / 2) == K_ERR_BUSY && cpu_mapping);
    assert(vm_memory_cap_unmap_page(&tables[0], first, &space, TEST_VA) == K_OK && !cpu_mapping);
    assert(vm_memory_cap_unmap_page(&tables[0], first, &space, TEST_VA) == K_ERR_VM_UNMAPPED);
    map_test_page(second);
    assert(cap_table_revoke(&tables[0], first) == 0);
    assert(cpu_mapping && cpu_unmaps == 1);
    assert(cap_table_revoke(&tables[0], second) == 0);
    return cpu_mapping ? 1 : 0;
}

/* A process that ends takes its mappings along, in either order */
static int cspace_teardown(void) {
    cpu_mapping = false;
    capability_table_t *table = cap_table_create();
    uint32_t handle;
    assert(table != NULL);
    assert(cap_table_grant(table, CAP_TYPE_MEMORY, 0x4000, MAP_RIGHTS, &handle) == 0);
    assert(vm_memory_cap_map_page(table, handle, &space, TEST_VA, PAGE_USER) == K_OK);
    cap_table_destroy(table);
    if (cpu_mapping) return 1;

    handle = grant(CAP_TYPE_MEMORY, 0x4000, MAP_RIGHTS);
    map_test_page(handle);
    assert(cap_access_end_object(&space) == K_OK);
    if (cpu_mapping) return 1;
    assert(cap_table_revoke(&tables[0], handle) == 0);
    assert(cpu_unmaps == 2);
    return 0;
}

/* The HMEM system calls, with a fake address space */
bh_operation_result_t bh_sys_hmem_map_cpu(bh_syscall_ctx_t *ctx);
bh_operation_result_t bh_sys_hmem_unmap_cpu(bh_syscall_ctx_t *ctx);
static unsigned regions;
static bool user_copy_fails;
bh_status_t bh_copy_from_user(void *dst, const void *src, size_t size) {
    memcpy(dst, src, size); return BH_OK;
}
bh_status_t bh_copy_to_user(void *dst, const void *src, size_t size) {
    if (user_copy_fails) return BH_ERR_FAULT;
    memcpy(dst, src, size); return BH_OK;
}
kstatus_t bh_status_to_kstatus(bh_status_t status) { return status == BH_OK ? K_OK : K_ERR_FAULT; }
int prot_domain_map_region(prot_domain_t *domain, uintptr_t va, uintptr_t pa, size_t size,
                           uint32_t flags) {
    (void)domain; (void)va; (void)pa; (void)size; (void)flags;
    cpu_mapping = true; return K_OK;
}
int prot_domain_unmap_region(prot_domain_t *domain, uintptr_t va, size_t size) {
    (void)domain; (void)va; (void)size;
    cpu_mapping = false; cpu_unmaps++; return K_OK;
}
int aspace_region_attach(address_space_t *as, uintptr_t base, size_t length, uint32_t prot,
                         uint32_t map_flags, vm_inherit_t inherit, vm_object_t *object,
                         uint64_t offset, vm_region_t **out) {
    (void)as; (void)base; (void)length; (void)prot; (void)map_flags; (void)inherit;
    (void)object; (void)offset; *out = NULL; regions++; return K_OK;
}
int aspace_region_detach(address_space_t *as, uintptr_t base) {
    (void)as; (void)base; regions--; return K_OK;
}

static int hmem_lifetime(void) {
    prot_domain_t domain = {0};
    bh_hmem_t object = {.size = 5000};
    bh_process_t process = {.security_sandbox_ctx = &tables[0], .addr_space = &space};
    space.prot_domain = &domain;
    uint32_t handle = grant(CAP_TYPE_HMEM, (uint64_t)(uintptr_t)&object,
                            CAP_RIGHT_HMEM_MAP_CPU);
    /* Not READ: cap_policy.c does not let an HMEM capability carry CAP_RIGHT_READ */
    bh_hmem_map_cpu_args_t map = {.struct_size = sizeof(map), .hmem_cap = handle,
                                  .access = BH_HMEM_ACCESS_EXECUTE};
    bh_hmem_unmap_cpu_args_t unmap = {.struct_size = sizeof(unmap), .hmem_cap = handle};
    bh_syscall_ctx_t map_call = {.process = &process};
    bh_syscall_ctx_t unmap_call = {.process = &process};
    map_call.regs.arg[0] = (uintptr_t)&map;
    unmap_call.regs.arg[0] = (uintptr_t)&unmap;

    assert(bh_sys_hmem_map_cpu(&map_call).value == K_OK);
    assert(cpu_mapping && object.cpu_map_count == 1 && regions == 1 && map.out_addr != 0);
    assert(bh_sys_hmem_map_cpu(&map_call).value == K_ERR_BUSY);
    assert(bh_sys_hmem_unmap_cpu(&unmap_call).value == K_OK);
    assert(!cpu_mapping && object.cpu_map_count == 0 && regions == 0);
    assert(bh_sys_hmem_unmap_cpu(&unmap_call).value == K_ERR_BAD_STATE);

    user_copy_fails = true;
    assert(bh_sys_hmem_map_cpu(&map_call).value == K_ERR_FAULT);
    assert(!cpu_mapping && object.cpu_map_count == 0 && regions == 0);
    user_copy_fails = false;

    assert(bh_sys_hmem_map_cpu(&map_call).value == K_OK && cpu_mapping);
    assert(cap_table_revoke(&tables[0], handle) == 0);
    return cpu_mapping || object.cpu_map_count != 0 || object.mapped_aspace || regions ? 1 : 0;
}

static int dma_lifetime(bool device_refuses) {
    uint8_t page[4096];
    iova_domain_t domain = {.iommu_hw_state = (void *)1};
    dma_buffer_t buffer = {.cpu_addr = page, .phys_addr = 0x4000,
        .iova = 0x8000, .size = sizeof(page), .pin_count = 1, .domain = &domain};
    uint32_t handle = grant(CAP_TYPE_DMA_GRANT, (uint64_t)(uintptr_t)&buffer,
                           CAP_RIGHT_DMA_MAP | CAP_RIGHT_MEMORY_UNMAP);
    assert(dma_buffer_map_device(handle, &buffer, DMA_MAP_TO_DEVICE) == 0);
    assert(device_mapping && buffer.mapped_to_device);
    if (device_refuses) {
        injected_unmap_error = K_ERR_TIMEOUT;
        if (cap_table_revoke(&tables[0], handle) == 0) return 1;
        assert(device_mapping && buffer.mapped_to_device); /* so it cannot be freed */
        injected_unmap_error = 0;
    }
    assert(cap_table_revoke(&tables[0], handle) == 0);
    assert(dma_buffer_map_device(handle, &buffer, DMA_MAP_TO_DEVICE) == -100);
    assert(dma_buffer_unmap_device(handle, &buffer, DMA_MAP_TO_DEVICE) == -100);
    printf("DMA mapping=%d owned=%d unmaps=%u iommu_unmaps=%u\n",
           device_mapping, buffer.owned_by_device, dma_unmaps, iommu_unmaps);
    if (device_mapping || buffer.mapped_to_device || buffer.owned_by_device) return 1;

    /* The buffer is usable again with new authority, and unmaps once on request */
    uint32_t next = grant(CAP_TYPE_DMA_GRANT, (uint64_t)(uintptr_t)&buffer,
                          CAP_RIGHT_DMA_MAP | CAP_RIGHT_MEMORY_UNMAP);
    unsigned before = iommu_unmaps;
    assert(dma_buffer_map_device(next, &buffer, DMA_MAP_TO_DEVICE) == 0);
    assert(dma_buffer_unmap_device(next, &buffer, DMA_MAP_TO_DEVICE) == 0);
    assert(cap_table_revoke(&tables[0], next) == 0);
    assert(!device_mapping && iommu_unmaps == before + 1);
    return 0;
}

/* A map that fails and cannot be undone: the device may have access, so the grant must be able
 * to end it, and nothing may be freed before. */
static int dma_map_failure(void) {
    uint8_t page[4096];
    iova_domain_t domain = {.iommu_hw_state = (void *)1};
    dma_buffer_t buffer = {.cpu_addr = page, .phys_addr = 0x4000,
        .iova = 0x8000, .size = sizeof(page), .pin_count = 1, .domain = &domain};
    uint32_t handle = grant(CAP_TYPE_DMA_GRANT, (uint64_t)(uintptr_t)&buffer,
                           CAP_RIGHT_DMA_MAP | CAP_RIGHT_MEMORY_UNMAP);

    /* Undone: the grant holds nothing, and the same buffer can be mapped later */
    injected_map_error = K_ERR_NO_RESOURCES;
    assert(dma_buffer_map_device(handle, &buffer, DMA_MAP_TO_DEVICE) == K_ERR_NO_RESOURCES);
    assert(!device_mapping && !buffer.mapped_to_device && !buffer.mapped_by_capability);

    injected_unmap_error = K_ERR_TIMEOUT;
    assert(dma_buffer_map_device(handle, &buffer, DMA_MAP_TO_DEVICE) == K_ERR_NO_RESOURCES);
    assert(device_mapping && buffer.mapped_to_device && buffer.iova == 0x8000);
    assert(dma_buffer_unpin(&buffer) != 0);
    if (cap_table_revoke(&tables[0], handle) == 0) return 1;

    injected_map_error = 0;
    injected_unmap_error = 0;
    assert(cap_table_revoke(&tables[0], handle) == 0);
    return device_mapping || buffer.mapped_to_device || buffer.owned_by_device ? 1 : 0;
}

static int grant_failure(void) {
    bh_dma_grant_create_args_t args = {.owner_id = 1, .device_id = 2,
        .paddr = 0x4000, .iova = 0x8000, .length = 4096};
    bh_dma_grant_id_t id;
    bh_dma_grant_state_t state;
    assert(bh_dma_grant_create(&args, &id) == K_OK);
    assert(bh_dma_grant_map(id) == K_OK);
    assert(bh_dma_grant_activate(id) == K_OK);
    injected_unmap_error = K_ERR_TIMEOUT;
    kstatus_t status = bh_dma_grant_revoke(id, 0);
    assert(bh_dma_grant_get_state(id, &state) == K_OK);
    printf("grant revoke=%d state=%d device_mapping=%d unmap_calls=%u\n",
           status, state, device_mapping, iommu_unmaps);
    if (status == K_OK || state == BH_DMA_GRANT_REVOKED) return 1;
    assert(bh_dma_grant_destroy(id) == K_ERR_BAD_STATE);
    injected_unmap_error = 0;
    assert(bh_dma_grant_revoke(id, 0) == K_OK && !device_mapping);
    assert(bh_dma_grant_get_state(id, &state) == K_OK && state == BH_DMA_GRANT_REVOKED);
    assert(bh_dma_grant_revoke(id, 0) == K_OK && iommu_unmaps == 2);
    assert(bh_dma_grant_destroy(id) == K_OK);
    return 0;
}

int main(int argc, char **argv) {
    assert(argc == 2);
    init_tables();
    if (!strcmp(argv[1], "stale")) return stale();
    if (!strcmp(argv[1], "remote-stale")) return remote_stale();
    if (!strcmp(argv[1], "cpu")) return cpu_lifetime();
    if (!strcmp(argv[1], "derived")) return derived_lifetime(0);
    if (!strcmp(argv[1], "derived-remote")) return derived_lifetime(1);
    if (!strcmp(argv[1], "inflight")) return in_flight();
    if (!strcmp(argv[1], "cpu-retry")) return cpu_retry();
    if (!strcmp(argv[1], "unmapped-before")) return unmapped_before();
    if (!strcmp(argv[1], "teardown")) return cspace_teardown();
    if (!strcmp(argv[1], "hmem")) return hmem_lifetime();
    if (!strcmp(argv[1], "dma")) return dma_lifetime(false);
    if (!strcmp(argv[1], "dma-retry")) return dma_lifetime(true);
    if (!strcmp(argv[1], "dma-map-failure")) return dma_map_failure();
    if (!strcmp(argv[1], "grant-failure")) return grant_failure();
    return 2;
}
