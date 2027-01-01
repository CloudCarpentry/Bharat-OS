#include <stdio.h>
#include <stdlib.h>
#include <assert.h>
#include <string.h>
#include "../../kernel/include/mm/aspace.h"
#include "../../kernel/include/mm/vm_object.h"
#include "../../kernel/include/mm/fault.h"
#include "../../kernel/include/hal/hal_pt.h"
#include "../../kernel/include/mm/tlb.h"
#include "../../kernel/include/hal/hal_tlb.h"
#include "../../kernel/include/mm/vm_mapping.h"
#include "../../kernel/include/arch/arch_caps.h"
#include "../../kernel/include/debug/mm_invariants.h"
#include "../../kernel/include/mm/numa_policy.h"
#include "../../kernel/include/mm/mem_account.h"
#include "../../kernel/include/mm/prot_domain.h"
#include "sched/sched.h"
#include "host/mm/aspace_change_stub.h"

// --- Fakes for everything below the fault engine and address-space layer ---

static uint8_t g_fake_page[4096];

static phys_addr_t fake_alloc_page(int node) {
    (void)node;
    return (phys_addr_t)(uintptr_t)g_fake_page;
}

static void fake_zero_page(phys_addr_t paddr, size_t size) {
    memset((void *)(uintptr_t)paddr, 0, size);
}

hal_pt_ops_t *active_hal_pt;
hal_tlb_ops_t *active_hal_tlb;
struct mm_debug_stats mm_stats;

void *kmalloc(size_t size) { return malloc(size); }
void kfree(void *ptr) { free(ptr); }
void console_log(console_log_level_t level, const char *fmt, ...) { (void)level; (void)fmt; }
void arch_cpu_relax(void) {}
void hal_cpu_write_back_code(const void *start, size_t size) { (void)start; (void)size; }
void hal_cpu_publish_code(bool in_use) { (void)in_use; }
arch_caps_t arch_get_caps(void) { return (arch_caps_t){0}; }
bh_thread_t *sched_current_thread(void) { return NULL; }
phys_addr_t vmm_get_kernel_root(void) { return 0x1000; }

int prot_domain_create(prot_domain_t **out) {
    *out = calloc(1, sizeof(**out));
    return *out ? K_OK : K_ERR_NO_MEMORY;
}
void prot_domain_destroy(prot_domain_t *domain) { free(domain); }
static kstatus_t g_domain_account_result = K_OK;
kstatus_t prot_domain_set_account(prot_domain_t *domain, struct mem_account *account) {
    (void)domain; (void)account;
    return g_domain_account_result;
}
int prot_domain_unmap_region(prot_domain_t *domain, uintptr_t vaddr, size_t size) {
    (void)domain; (void)vaddr; (void)size;
    return K_OK;
}
int prot_domain_protect_region(prot_domain_t *domain, uintptr_t vaddr, size_t size, uint32_t flags) {
    (void)domain; (void)vaddr; (void)size; (void)flags;
    return K_OK;
}

static bool g_page_present = false;

/* No region of these tests is a demand region, see mm/test_demand_region.c */
int prot_domain_map_region(prot_domain_t *domain, uintptr_t vaddr, uintptr_t paddr, size_t size,
                           uint32_t flags) {
    (void)domain; (void)vaddr; (void)paddr; (void)size; (void)flags;
    abort();
}
page_t *phys_to_page(phys_addr_t phys) { (void)phys; abort(); }
phys_addr_t page_to_phys(page_t *page) { (void)page; abort(); }

/* Every page is backed by the address 1 MiB above it, except the second */
int prot_domain_query_region(prot_domain_t *domain, uintptr_t vaddr, uintptr_t *paddr,
                             uint32_t *flags) {
    (void)domain;
    if (vaddr == 0x1000) { /* the page of the fault tests */
        *flags = VM_PROT_USER;
        return g_page_present ? K_OK : K_ERR_VM_UNMAPPED;
    }
    if (vaddr == 0x11000) return K_ERR_VM_UNMAPPED;
    *paddr = vaddr + 0x100000;
    *flags = 0;
    return K_OK;
}
static uintptr_t g_freed[4];
static uint32_t g_freed_count;
void pmm_free_page(void *page) {
    assert(g_freed_count < 4);
    g_freed[g_freed_count++] = (uintptr_t)page;
}
static uint32_t g_window_releases;
void mpu_user_window_release(address_space_t *aspace) {
    assert(aspace->prot_domain == NULL);
    g_window_releases++;
}

/* The test installs fake_alloc_page(), so the real allocator is never reached. */
phys_addr_t mm_alloc_page_policy_at(const numa_affinity_t *policy, uintptr_t addr) {
    (void)policy; (void)addr;
    abort();
}
void mm_free_page(phys_addr_t page) { (void)page; abort(); }
void *physmap_phys_to_virt(phys_addr_t paddr) { (void)paddr; abort(); }
phys_addr_t physmap_virt_to_phys(const void *virt) { (void)virt; abort(); }

#define TEST(name) void name()
#define ASSERT_EQ(a, b) assert((a) == (b))
#define ASSERT_NE(a, b) assert((a) != (b))
#define ASSERT_NOT_NULL(a) assert((a) != NULL)

extern void hal_pt_init(void);

static hal_pt_ops_t mock_pt_ops = {0};
static int map_page_called = 0;
static int map_page_result = 0;

static phys_addr_t mock_create_address_space(phys_addr_t root) {
    return root;
}

static void mock_destroy_address_space(phys_addr_t root) {
    (void)root;
}

static int mock_map_page(phys_addr_t root_pt, virt_addr_t vaddr, phys_addr_t paddr, uint32_t flags) {
    (void)root_pt;
    (void)vaddr;
    (void)paddr;
    (void)flags;
    map_page_called++;
    return map_page_result;
}

static int mock_query_page(phys_addr_t root_pt, virt_addr_t vaddr, phys_addr_t *paddr, uint32_t *flags) {
    (void)root_pt;
    (void)vaddr;
    (void)paddr;
    (void)flags;
    return g_page_present ? 0 : -2;
}

static hal_tlb_ops_t mock_tlb_ops = {0};

void hal_pt_init(void) {
    mock_pt_ops.create_address_space = mock_create_address_space;
    mock_pt_ops.destroy_address_space = mock_destroy_address_space;
    mock_pt_ops.map_page = mock_map_page;
    mock_pt_ops.query_page = mock_query_page;
    active_hal_pt = &mock_pt_ops;

    // We also mock active_hal_tlb since tlb_shootdown.c relies on it!
    active_hal_tlb = &mock_tlb_ops;
}

static int mock_tlb_invalidate_all_called = 0;
int tlb_invalidate_all(vm_aspace_t *as, uintptr_t va, size_t len, tlb_inv_kind_t kind) {
    (void)as;
    (void)va;
    (void)len;
    (void)kind;
    mock_tlb_invalidate_all_called++;
    return 0;
}
int tlb_invalidate_changed(vm_aspace_t *as, uintptr_t va, size_t len, tlb_inv_kind_t kind) {
    return tlb_invalidate_all(as, va, len, kind);
}

TEST(fault_invalid_event) {
    printf("Running fault_invalid_event...\n");
    ASSERT_EQ(vm_handle_fault(NULL), VM_FAULT_KILL);

    vm_fault_event_t event = {0};
    ASSERT_EQ(vm_handle_fault(&event), VM_FAULT_KILL); // no aspace
    printf("Passed fault_invalid_event\n");
}

TEST(fault_no_region_lookup) {
    printf("Running fault_no_region_lookup...\n");
    address_space_t *as = NULL;
    ASSERT_EQ(0, aspace_create(&as, 0));
    ASSERT_NOT_NULL(as);

    vm_fault_event_t event = {
        .aspace = as,
        .fault_addr = 0x1000,
        .access = VM_FAULT_READ,
        .arch_code = 0
    };

    ASSERT_EQ(vm_handle_fault(&event), VM_FAULT_KILL); // VM_FAULT_SIGSEGV converts to KILL
    aspace_destroy(as);
    printf("Passed fault_no_region_lookup\n");
}

TEST(fault_permission_denied) {
    printf("Running fault_permission_denied...\n");
    address_space_t *as = NULL;
    ASSERT_EQ(0, aspace_create(&as, 0));
    ASSERT_NOT_NULL(as);

    vm_object_t *obj = vm_object_create_anon(0x1000, 0);
    aspace_region_attach(as, 0x1000, 0x1000, VM_PROT_READ, 0, VM_INHERIT_NONE, obj, 0, NULL);

    vm_fault_event_t event = {
        .aspace = as,
        .fault_addr = 0x1000,
        .access = VM_FAULT_WRITE, // requested write, region is read-only
        .arch_code = 0
    };

    ASSERT_EQ(vm_handle_fault(&event), VM_FAULT_KILL);

    event.access = VM_FAULT_EXEC;
    ASSERT_EQ(vm_handle_fault(&event), VM_FAULT_KILL);

    aspace_destroy(as);
    vm_object_release(obj);
    printf("Passed fault_permission_denied\n");
}

TEST(fault_read_denied_without_read_permission) {
    printf("Running fault_read_denied_without_read_permission...\n");
    address_space_t *as = NULL;
    ASSERT_EQ(0, aspace_create(&as, 0));

    vm_object_t *obj = vm_object_create_anon(0x1000, 0);
    aspace_region_attach(as, 0x1000, 0x1000, 0, 0, VM_INHERIT_NONE, obj, 0, NULL);

    vm_fault_event_t event = {
        .aspace = as,
        .fault_addr = 0x1000,
        .access = VM_FAULT_READ,
        .arch_code = 0
    };

    map_page_called = 0;
    ASSERT_EQ(vm_handle_fault(&event), VM_FAULT_KILL);
    ASSERT_EQ(map_page_called, 0);

    aspace_destroy(as);
    vm_object_release(obj);
    printf("Passed fault_read_denied_without_read_permission\n");
}

TEST(fault_on_present_page_is_not_remapped) {
    printf("Running fault_on_present_page_is_not_remapped...\n");
    address_space_t *as = NULL;
    ASSERT_EQ(0, aspace_create(&as, 0));

    vm_object_t *obj = vm_object_create_anon(0x1000, 0);
    aspace_region_attach(as, 0x1000, 0x1000, VM_PROT_READ | VM_PROT_WRITE, 0, VM_INHERIT_NONE, obj, 0, NULL);

    vm_fault_event_t event = {
        .aspace = as,
        .fault_addr = 0x1000,
        .access = VM_FAULT_WRITE,
        .arch_code = 0
    };

    map_page_called = 0;
    g_page_present = true;
    ASSERT_EQ(vm_handle_fault(&event), VM_FAULT_KILL);
    ASSERT_EQ(map_page_called, 0);
    g_page_present = false;

    aspace_destroy(as);
    vm_object_release(obj);
    printf("Passed fault_on_present_page_is_not_remapped\n");
}

TEST(fault_object_resolution_failure) {
    printf("Running fault_object_resolution_failure...\n");
    address_space_t *as = NULL;
    ASSERT_EQ(0, aspace_create(&as, 0));
    ASSERT_NOT_NULL(as);

    vm_object_t *obj = vm_object_create_anon(0x1000, 0);
    obj->ops = NULL; // Break the object ops to trigger resolution failure
    aspace_region_attach(as, 0x1000, 0x1000, VM_PROT_READ, 0, VM_INHERIT_NONE, obj, 0, NULL);

    vm_fault_event_t event = {
        .aspace = as,
        .fault_addr = 0x1000,
        .access = VM_FAULT_READ,
        .arch_code = 0
    };

    ASSERT_EQ(vm_handle_fault(&event), VM_FAULT_KILL); // SIGBUS -> KILL

    aspace_destroy(as);
    vm_object_release(obj);
    printf("Passed fault_object_resolution_failure\n");
}

TEST(fault_success_path) {
    printf("Running fault_success_path...\n");
    address_space_t *as = NULL;
    ASSERT_EQ(0, aspace_create(&as, 0));
    ASSERT_NOT_NULL(as);

    vm_object_t *obj = vm_object_create_anon(0x1000, 0);
    aspace_region_attach(as, 0x1000, 0x1000, VM_PROT_READ | VM_PROT_WRITE, 0, VM_INHERIT_NONE, obj, 0, NULL);

    vm_fault_event_t event = {
        .aspace = as,
        .fault_addr = 0x1000,
        .access = VM_FAULT_READ | VM_FAULT_WRITE,
        .arch_code = 0
    };

    map_page_called = 0;
    map_page_result = 0; // success
    mock_tlb_invalidate_all_called = 0;

    vm_fault_result_t res = vm_handle_fault(&event);
    ASSERT_EQ(res, VM_FAULT_RESOLVED);
    ASSERT_EQ(map_page_called, 1);
    ASSERT_EQ(mock_tlb_invalidate_all_called, 1);

    aspace_destroy(as);
    vm_object_release(obj);
    printf("Passed fault_success_path\n");
}

TEST(fault_backend_repair_failure) {
    printf("Running fault_backend_repair_failure...\n");
    address_space_t *as = NULL;
    ASSERT_EQ(0, aspace_create(&as, 0));
    ASSERT_NOT_NULL(as);

    vm_object_t *obj = vm_object_create_anon(0x1000, 0);
    aspace_region_attach(as, 0x1000, 0x1000, VM_PROT_READ, 0, VM_INHERIT_NONE, obj, 0, NULL);

    vm_fault_event_t event = {
        .aspace = as,
        .fault_addr = 0x1000,
        .access = VM_FAULT_READ,
        .arch_code = 0
    };

    map_page_called = 0;
    map_page_result = -4; // ENOSYS - mock failure in hal_pt->map_page
    mock_tlb_invalidate_all_called = 0;

    ASSERT_EQ(vm_handle_fault(&event), VM_FAULT_KILL); // Returns KILL on backend failure ENOSYS
    ASSERT_EQ(map_page_called, 1);
    ASSERT_EQ(mock_tlb_invalidate_all_called, 0); // shouldn't reach TLB invalidation

    aspace_destroy(as);
    vm_object_release(obj);
    printf("Passed fault_backend_repair_failure\n");
}

TEST(aspace_destroy_gives_memory_back) {
    printf("Running aspace_destroy_gives_memory_back...\n");
    address_space_t *as = NULL;
    vm_region_t *owned = NULL;
    ASSERT_EQ(0, aspace_create(&as, 0));
    ASSERT_EQ(0, aspace_region_reserve(as, 0x10000, 0x3000, VM_PROT_READ, 0, VM_INHERIT_NONE, &owned));
    ASSERT_EQ(0, aspace_region_reserve(as, 0x20000, 0x1000, VM_PROT_READ, 0, VM_INHERIT_NONE, NULL));
    owned->region_flags |= VM_REGION_FLAG_OWNS_PAGES;

    /* A CPU that uses the tables could still reach the pages */
    ASSERT_EQ(K_OK, aspace_activate_on_cpu(as, 2));
    ASSERT_EQ(K_ERR_BUSY, aspace_destroy(as));
    ASSERT_EQ(0U, g_freed_count);
    ASSERT_EQ(K_OK, aspace_deactivate_on_cpu(as, 2));

    g_window_releases = 0;
    ASSERT_EQ(0, aspace_destroy(as));
    ASSERT_EQ(2U, g_freed_count);
    ASSERT_EQ(0x110000U, g_freed[0]);
    ASSERT_EQ(0x112000U, g_freed[1]);
    ASSERT_EQ(1U, g_window_releases);
    printf("Passed aspace_destroy_gives_memory_back\n");
}

/* The space, its regions and the pages that it owns are paid for as long as they exist */
TEST(aspace_is_charged_to_its_account) {
    printf("Running aspace_is_charged_to_its_account...\n");
    mem_account_t *account = mem_account_create(sizeof(address_space_t) - 1U);
    address_space_t *as = NULL;
    vm_region_t *owned = NULL;
    ASSERT_EQ(0, aspace_create(&as, 0));
    ASSERT_EQ(K_ERR_QUOTA_EXCEEDED, aspace_set_account(as, account));
    account->limit = 1U << 20;
    g_domain_account_result = K_ERR_QUOTA_EXCEEDED;
    ASSERT_EQ(K_ERR_QUOTA_EXCEEDED, aspace_set_account(as, account));
    g_domain_account_result = K_OK;
    ASSERT_EQ(0U, account->used);
    ASSERT_EQ(K_OK, aspace_set_account(as, account));
    ASSERT_EQ(K_ERR_BAD_STATE, aspace_set_account(as, account));
    const size_t space = account->used;

    ASSERT_EQ(0, aspace_region_reserve(as, 0x10000, 0x3000, VM_PROT_READ, 0, VM_INHERIT_NONE, &owned));
    const size_t region = account->used - space;
    assert(region >= sizeof(vm_region_t));
    account->limit = account->used;
    ASSERT_EQ(K_ERR_QUOTA_EXCEEDED, aspace_region_reserve(as, 0x20000, 0x1000, VM_PROT_READ, 0, VM_INHERIT_NONE, NULL));
    account->limit = 1U << 20;
    ASSERT_EQ(0, aspace_region_reserve(as, 0x20000, 0x1000, VM_PROT_READ, 0, VM_INHERIT_NONE, NULL));
    ASSERT_EQ(0, aspace_region_detach(as, 0x20000));
    ASSERT_EQ(space + region, account->used);
    /* The loader charges the pages of an image. Two of these three were backed. */
    owned->region_flags |= VM_REGION_FLAG_OWNS_PAGES;
    ASSERT_EQ(K_OK, mem_account_charge(account, 2U * PAGE_SIZE));

    /* A page fault above the limit ends the program and allocates nothing */
    vm_object_t *obj = vm_object_create_anon(0x1000, 0);
    aspace_region_attach(as, 0x1000, 0x1000, VM_PROT_READ, 0, VM_INHERIT_NONE, obj, 0, NULL);
    vm_fault_event_t event = {.aspace = as, .fault_addr = 0x1000, .access = VM_FAULT_READ};
    map_page_called = 0;
    map_page_result = 0;
    account->limit = account->used;
    ASSERT_EQ(VM_FAULT_KILL, vm_handle_fault(&event));
    ASSERT_EQ(0, map_page_called);
    ASSERT_EQ(account->limit, account->used);
    account->limit += PAGE_SIZE;
    ASSERT_EQ(VM_FAULT_RESOLVED, vm_handle_fault(&event));
    ASSERT_EQ(account->limit, account->used);

    g_freed_count = 0;
    ASSERT_EQ(0, aspace_destroy(as));
    vm_object_release(obj);
    ASSERT_EQ(2U, g_freed_count);
    ASSERT_EQ(PAGE_SIZE, account->used);
    ASSERT_EQ(1U, account->refs);
    mem_account_put(account);
    printf("Passed aspace_is_charged_to_its_account\n");
}

int main() {
    hal_pt_init();

    vm_object_test_set_allocators(fake_alloc_page, fake_zero_page);

    fault_invalid_event();
    fault_no_region_lookup();
    fault_permission_denied();
    fault_read_denied_without_read_permission();
    fault_on_present_page_is_not_remapped();
    fault_object_resolution_failure();
    fault_success_path();
    fault_backend_repair_failure();
    aspace_destroy_gives_memory_back();
    aspace_is_charged_to_its_account();

    vm_object_test_reset_allocators();

    printf("All FAULT tests passed successfully!\n");
    return 0;
}
