#include <mm/prot_domain.h>
#include <mm.h>
#include <mm/mem_account.h>
#include <hal/hal_pt.h>
#include <hal/hal_mpu.h>
#include <hal/hal_mm.h>
#include <hal/hal_mpa.h>
#include <kernel/status.h>
#include <hal/hal.h>
#include <hal/hal_ipi.h>
#include <time/ktime.h>
#define VM_MAP_EXEC_OK (1ULL << 4)
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int mock_set_root_calls = 0;
static void mock_set_root(phys_addr_t root) {
    (void)root;
    mock_set_root_calls++;
}
static mem_protect_ops_t mock_mem_protect = {
    .cpu_ops = {
        .set_root = mock_set_root
    }
};
mem_protect_ops_t *active_mem_protect = NULL;

// Mock memory management
void* kmalloc(size_t s) {
    return malloc(s);
}
void kfree(void* p) {
    free(p);
}

// Global active caps
static hal_mm_backend_kind_t mock_backend_kind = HAL_MM_BACKEND_NONE;
void hal_mm_backend_caps(hal_mm_backend_caps_t *out) {
    memset(out, 0, sizeof(*out));
    out->kind = mock_backend_kind;
    out->max_regions = 16;
}

// Track PT calls
static int pt_create_calls = 0;
static int pt_destroy_calls = 0;
static int pt_map_calls = 0;
static int pt_unmap_calls = 0;
static int pt_protect_calls = 0;
static int pt_query_calls = 0;

static int pt_inject_ret = 0;

// Page tables that the mocked HAL makes, and those that the next call adds or frees
static int32_t pt_pages = 0;
static int32_t pt_next_change = 0;
int32_t mm_pt_page_count(void) { return pt_pages; }

phys_addr_t vmm_get_kernel_root(void) {
    return 0x5000;
}

static phys_addr_t mock_create_address_space(phys_addr_t kernel_root_table) {
    pt_create_calls++;
    pt_pages += 1;
    return 0x9000;
}
static void mock_destroy_address_space(phys_addr_t root_pt) {
    pt_destroy_calls++;
}
static int mock_map_range(phys_addr_t root_pt, virt_addr_t vaddr, phys_addr_t paddr, size_t size, uint32_t flags) {
    pt_map_calls++;
    pt_pages += pt_next_change;
    return pt_inject_ret;
}
static int mock_unmap_range(phys_addr_t root_pt, virt_addr_t vaddr, size_t size) {
    pt_unmap_calls++;
    pt_pages += pt_next_change;
    return pt_inject_ret;
}
static int mock_protect_range(phys_addr_t root_pt, virt_addr_t vaddr, size_t size, uint32_t new_flags) {
    pt_protect_calls++;
    return pt_inject_ret;
}
static int mock_query_mapping(phys_addr_t root_pt, virt_addr_t vaddr, phys_addr_t *paddr, size_t *mapped_size, uint32_t *flags) {
    pt_query_calls++;
    if (paddr) *paddr = 0x8000;
    return pt_inject_ret;
}

phys_addr_t hal_pt_create_address_space(phys_addr_t kernel_root_table) {
    if (active_hal_pt && active_hal_pt->create_address_space) {
        return active_hal_pt->create_address_space(kernel_root_table);
    }
    return 0;
}
void hal_pt_destroy_address_space(phys_addr_t root_pt) {
    if (active_hal_pt && active_hal_pt->destroy_address_space) {
        active_hal_pt->destroy_address_space(root_pt);
    }
}
int hal_pt_map_range(phys_addr_t root_pt, virt_addr_t vaddr, phys_addr_t paddr, size_t size, uint32_t flags) {
    if (active_hal_pt && active_hal_pt->map_range) {
        return active_hal_pt->map_range(root_pt, vaddr, paddr, size, flags);
    }
    return -1;
}
int hal_pt_unmap_range(phys_addr_t root_pt, virt_addr_t vaddr, size_t size) {
    if (active_hal_pt && active_hal_pt->unmap_range) {
        return active_hal_pt->unmap_range(root_pt, vaddr, size);
    }
    return -1;
}
int hal_pt_protect_range(phys_addr_t root_pt, virt_addr_t vaddr, size_t size, uint32_t new_flags) {
    if (active_hal_pt && active_hal_pt->protect_range) {
        return active_hal_pt->protect_range(root_pt, vaddr, size, new_flags);
    }
    return -1;
}
int hal_pt_query_mapping(phys_addr_t root_pt, virt_addr_t vaddr, phys_addr_t *paddr, size_t *mapped_size, uint32_t *flags) {
    if (active_hal_pt && active_hal_pt->query_mapping) {
        return active_hal_pt->query_mapping(root_pt, vaddr, paddr, mapped_size, flags);
    }
    return -1;
}

static hal_pt_ops_t mock_hal_pt_ops = {
    .create_address_space = mock_create_address_space,
    .destroy_address_space = mock_destroy_address_space,
    .map_range = mock_map_range,
    .unmap_range = mock_unmap_range,
    .protect_range = mock_protect_range,
    .query_mapping = mock_query_mapping,
};

hal_pt_ops_t *active_hal_pt = &mock_hal_pt_ops;

void hal_pt_init(void) {}

// Track MPU calls
static int mpu_program_calls = 0;
static int mpu_disable_calls = 0;
static int mpu_caps_calls = 0;

static int mpu_inject_ret = 0;
static int mpu_fail_program_at = 0; /* fail the n-th call from now, 0 never */

#define TEST_CPUS 2
#define TEST_REGIONS 16
static uint32_t test_cpu = 0;
static struct { phys_addr_t base; size_t size; uint32_t flags; bool open; } hw[TEST_CPUS][TEST_REGIONS];

uint32_t hal_cpu_get_id(void) { return test_cpu; }
hal_irq_state_t hal_irq_save_disable(void) { return 0; }
void hal_irq_restore(hal_irq_state_t state) { (void)state; }

/* The interrupted CPU answers at once, or not before test_answer_after further polls */
static uint32_t test_ipis;
static uint32_t test_answer_after;
static uint32_t test_asked_cpu;
static uint64_t test_now;
static void test_answer(void) {
    uint32_t self = test_cpu;
    test_cpu = test_asked_cpu;
    prot_domain_serve_reload();
    test_cpu = self;
}
void hal_ipi_send(uint32_t cpu, hal_ipi_reason_t reason) {
    assert(reason == HAL_IPI_TLB_SHOOTDOWN && cpu != test_cpu);
    ++test_ipis;
    test_asked_cpu = cpu;
    if (test_answer_after == 0U) test_answer();
}
void arch_cpu_relax(void) {
    test_now += BH_KTIME_NS_PER_MS;
    if (test_answer_after != 0U && --test_answer_after == 0U) test_answer();
}
bh_kdeadline_t bh_deadline_after_ns(uint64_t duration) { return test_now + duration; }
bool bh_deadline_expired(bh_kdeadline_t deadline) { return test_now >= deadline; }
void kernel_panic(const char *message) { fprintf(stderr, "panic: %s\n", message); abort(); }

static int mock_mpu_program_region(uint32_t region_id, phys_addr_t base, size_t size, uint32_t flags) {
    mpu_program_calls++;
    if (mpu_fail_program_at != 0 && --mpu_fail_program_at == 0) return K_ERR_DENIED;
    if (mpu_inject_ret != 0) return mpu_inject_ret;
    assert(region_id < TEST_REGIONS);
    hw[test_cpu][region_id].base = base;
    hw[test_cpu][region_id].size = size;
    hw[test_cpu][region_id].flags = flags;
    hw[test_cpu][region_id].open = true;
    return 0;
}
static int mock_mpu_disable_region(uint32_t region_id) {
    mpu_disable_calls++;
    if (mpu_inject_ret != 0) return mpu_inject_ret;
    assert(region_id < TEST_REGIONS);
    hw[test_cpu][region_id].open = false;
    return 0;
}

/* Rights that the current CPU's hardware grants at an address, or -1. */
static int hw_rights(phys_addr_t addr) {
    for (int i = 0; i < TEST_REGIONS; i++) {
        if (hw[test_cpu][i].open && addr >= hw[test_cpu][i].base &&
            addr - hw[test_cpu][i].base < hw[test_cpu][i].size) {
            return (int)hw[test_cpu][i].flags;
        }
    }
    return -1;
}
static const hal_mpu_caps_t mock_mpu_caps = {
    .max_regions = 16,
    .supports_subregions = false,
    .requires_power_of_two_size = false,
    .min_region_alignment = 32
};
static const hal_mpu_caps_t* mock_mpu_get_caps(void) {
    mpu_caps_calls++;
    return &mock_mpu_caps;
}

static hal_mpu_ops_t mock_hal_mpu_ops = {
    .program_region = mock_mpu_program_region,
    .disable_region = mock_mpu_disable_region,
    .get_caps = mock_mpu_get_caps,
};

// Reset trackers
static void reset_counters(void) {
    pt_create_calls = 0;
    pt_destroy_calls = 0;
    pt_map_calls = 0;
    pt_unmap_calls = 0;
    pt_protect_calls = 0;
    pt_query_calls = 0;
    pt_inject_ret = 0;

    mpu_program_calls = 0;
    mpu_disable_calls = 0;
    mpu_caps_calls = 0;
    mpu_inject_ret = 0;
}

void test_mmu_full_truth(void) {
    printf("Running test_mmu_full_truth...\n");
    reset_counters();
    mock_backend_kind = HAL_MM_BACKEND_MMU_FULL;
    prot_domain_init();

    prot_domain_t* domain = NULL;
    int ret = prot_domain_create(&domain);
    assert(ret == K_OK);
    assert(domain != NULL);
    assert(domain->mode == PROT_MODE_MMU_FULL);
    assert(pt_create_calls == 1);

    // Test map
    ret = prot_domain_map_region(domain, 0x1000, 0x2000, 4096, 0);
    assert(ret == K_OK);
    assert(pt_map_calls == 1);

    // Test fail propagation
    pt_inject_ret = K_ERR_DENIED;
    ret = prot_domain_map_region(domain, 0x3000, 0x4000, 4096, 0);
    assert(ret == K_ERR_DENIED);
    assert(pt_map_calls == 2);

    // Test unmap
    pt_inject_ret = K_OK;
    ret = prot_domain_unmap_region(domain, 0x1000, 4096);
    assert(ret == K_OK);
    assert(pt_unmap_calls == 1);

    // Test protect
    ret = prot_domain_protect_region(domain, 0x1000, 4096, 0);
    assert(ret == K_OK);
    assert(pt_protect_calls == 1);

    // Test query
    uintptr_t pa = 0;
    ret = prot_domain_query_region(domain, 0x1000, &pa, NULL);
    assert(ret == K_OK);
    assert(pa == 0x8000);
    assert(pt_query_calls == 1);

    prot_domain_destroy(domain);
    assert(pt_destroy_calls == 1);
    printf("test_mmu_full_truth passed!\n");
}

/* Page tables are paid for before a mapping is made, and exactly afterwards */
void test_page_tables_are_charged(void) {
    reset_counters();
    mock_backend_kind = HAL_MM_BACKEND_MMU_FULL;
    prot_domain_init();
    prot_domain_t *domain = NULL;
    mem_account_t *account = mem_account_create(PAGE_SIZE - 1U);
    assert(prot_domain_create(&domain) == K_OK);
    assert(prot_domain_set_account(domain, account) == K_ERR_QUOTA_EXCEEDED);
    account->limit = 12U * PAGE_SIZE;
    assert(prot_domain_set_account(domain, account) == K_OK && account->used == PAGE_SIZE);
    assert(prot_domain_set_account(domain, account) == K_ERR_BAD_STATE);

    pt_next_change = 3;
    assert(prot_domain_map_region(domain, 0x1000, 0x2000, 4096, 0) == K_OK);
    assert(account->used == 4U * PAGE_SIZE);
    /* A failed mapping can leave tables behind */
    pt_next_change = 1;
    pt_inject_ret = K_ERR_NO_MEMORY;
    assert(prot_domain_map_region(domain, 0x1000, 0x2000, 4096, 0) == K_ERR_NO_MEMORY);
    assert(account->used == 5U * PAGE_SIZE);
    pt_inject_ret = 0;
    pt_next_change = -2;
    assert(prot_domain_unmap_region(domain, 0x1000, 4096) == K_OK);
    assert(account->used == 3U * PAGE_SIZE);

    /* Refused before the tables are touched, if they might need more than is left */
    account->limit = 5U * PAGE_SIZE;
    pt_next_change = 0;
    const int calls = pt_map_calls;
    assert(prot_domain_map_region(domain, 0x1000, 0x2000, 4096, 0) == K_ERR_QUOTA_EXCEEDED);
    assert(pt_map_calls == calls && account->used == 3U * PAGE_SIZE);
    prot_domain_destroy(domain);
    assert(account->used == 0U);
    mem_account_put(account);
}

void test_mmu_lite_truth(void) {
    printf("Running test_mmu_lite_truth...\n");
    reset_counters();
    mock_backend_kind = HAL_MM_BACKEND_MMU_LITE;
    prot_domain_init();

    prot_domain_t* domain = NULL;
    int ret = prot_domain_create(&domain);
    assert(ret == K_OK);
    assert(domain != NULL);
    assert(domain->mode == PROT_MODE_MMU_LITE);

    // Test map with VM_MAP_EXEC_OK
    ret = prot_domain_map_region(domain, 0x1000, 0x2000, 4096, VM_MAP_EXEC_OK);
    assert(ret == K_OK);
    assert(pt_map_calls == 1); // Real backend was called

    // Test alignment checks
    ret = prot_domain_map_region(domain, 0x1001, 0x2000, 4096, 0);
    assert(ret == K_ERR_INVALID_ARG);
    assert(pt_map_calls == 1); // No backend call for bad arguments

    // Unmap
    ret = prot_domain_unmap_region(domain, 0x1000, 4096);
    assert(ret == K_OK);
    assert(pt_unmap_calls == 1);

    // Protect
    ret = prot_domain_protect_region(domain, 0x1000, 4096, 0);
    assert(ret == K_OK);
    assert(pt_protect_calls == 1);

    // Invariant: no success without backend call
    reset_counters();
    active_hal_pt = NULL; // Unregister PT ops to simulate missing backend
    ret = prot_domain_map_region(domain, 0x1000, 0x2000, 4096, 0);
    assert(ret == K_ERR_UNSUPPORTED);
    assert(pt_map_calls == 0);

    active_hal_pt = &mock_hal_pt_ops;
    prot_domain_destroy(domain);
    printf("test_mmu_lite_truth passed!\n");
}

void test_mpu_truth(void) {
    printf("Running test_mpu_truth...\n");
    reset_counters();
    mock_backend_kind = HAL_MM_BACKEND_MPU_ONLY;
    hal_mpu_register_ops(&mock_hal_mpu_ops);
    prot_domain_init();

    prot_domain_t* domain = NULL;
    int ret = prot_domain_create(&domain);
    assert(ret == K_OK);
    assert(domain != NULL);
    assert(domain->mode == PROT_MODE_MPU_ONLY);

    // Test map region (records region in domain state)
    ret = prot_domain_map_region(domain, 0x1000, 0x1000, 4096, 0);
    assert(ret == K_OK);
    assert(pt_map_calls == 0); // No PT operations invoked for MPU

    // Test activate: programs active regions to hardware MPU
    ret = prot_domain_activate(domain);
    assert(ret == K_OK);
    assert(mpu_program_calls == 1); // 1 active region programmed

    // Test overlap rejection
    ret = prot_domain_map_region(domain, 0x1000, 0x1000, 4096, 0);
    assert(ret == K_ERR_VM_ALREADY_MAPPED);

    // Test protect region
    ret = prot_domain_protect_region(domain, 0x1000, 4096, 1);
    assert(ret == K_OK);
    ret = prot_domain_activate(domain);
    assert(ret == K_OK);
    assert(mpu_program_calls == 3); // By the change itself and by the activation

    // Test query region
    uintptr_t pa = 0;
    uint32_t flags = 0;
    ret = prot_domain_query_region(domain, 0x1000, &pa, &flags);
    assert(ret == K_OK);
    assert(pa == 0x1000);
    assert(flags == 1);

    // Test unmap region
    ret = prot_domain_unmap_region(domain, 0x1000, 4096);
    assert(ret == K_OK);

    // Test fail-closed when active_hal_mpu is removed
    active_hal_mpu = NULL;
    ret = prot_domain_map_region(domain, 0x2000, 0x2000, 4096, 0);
    assert(ret == K_ERR_UNSUPPORTED);

    active_hal_mpu = &mock_hal_mpu_ops;
    prot_domain_destroy(domain);
    printf("test_mpu_truth passed!\n");
}

/* Changes to the domain that is loaded take effect before the call returns. */
void test_mpu_changes_reach_hardware_at_once(void) {
    printf("Running test_mpu_changes_reach_hardware_at_once...\n");
    reset_counters();
    mock_backend_kind = HAL_MM_BACKEND_MPU_ONLY;
    hal_mpu_register_ops(&mock_hal_mpu_ops);
    prot_domain_init();
    prot_domain_t *a = NULL;
    prot_domain_t *b = NULL;
    assert(prot_domain_create(&a) == K_OK);
    assert(prot_domain_create(&b) == K_OK);
    assert(prot_domain_map_region(a, 0x1000, 0x1000, 0x1000, 1) == K_OK);
    assert(prot_domain_map_region(b, 0x5000, 0x5000, 0x1000, 1) == K_OK);
    assert(hw_rights(0x1000) == -1); /* not loaded yet */
    assert(prot_domain_activate(a) == K_OK);
    assert(hw_rights(0x1000) == 1);
    assert(hw_rights(0x5000) == -1);

    assert(prot_domain_protect_region(a, 0x1000, 0x1000, 3) == K_OK);
    assert(hw_rights(0x1000) == 3);
    assert(prot_domain_map_region(a, 0x3000, 0x3000, 0x1000, 1) == K_OK);
    assert(hw_rights(0x3000) == 1);
    assert(prot_domain_unmap_region(a, 0x1000, 0x1000) == K_OK);
    assert(hw_rights(0x1000) == -1);
    assert(hw_rights(0x3000) == 1);

    /* A region that the hardware did not close stays recorded */
    mpu_inject_ret = K_ERR_DENIED;
    assert(prot_domain_unmap_region(a, 0x3000, 0x1000) == K_ERR_DENIED);
    assert(prot_domain_query_region(a, 0x3000, NULL, NULL) == K_OK);
    mpu_inject_ret = 0;

    /* The unloaded domain must not touch the loaded one's regions */
    assert(prot_domain_unmap_region(b, 0x5000, 0x1000) == K_OK);
    prot_domain_destroy(b);
    assert(hw_rights(0x3000) == 1);

    /* This CPU cannot reach the region registers of another one, but asks it to close them */
    assert(prot_domain_map_region(a, 0x9000, 0x9000, 0x1000, 3) == K_OK);
    test_cpu = 1;
    test_ipis = 0;
    assert(prot_domain_protect_region(a, 0x9000, 0x1000, 1) == K_OK);
    test_cpu = 0;
    assert(test_ipis == 1U && hw_rights(0x9000) == 1);
    test_cpu = 1;
    test_answer_after = 5U;
    assert(prot_domain_unmap_region(a, 0x9000, 0x1000) == K_OK);
    assert(test_answer_after == 0U && test_ipis == 2U);
    test_cpu = 0;
    assert(hw_rights(0x9000) == -1 && hw_rights(0x3000) == 1);

    /* Without an answer the region is not gone, and removing it can be repeated */
    test_cpu = 1;
    test_answer_after = 1000000U;
    assert(prot_domain_unmap_region(a, 0x3000, 0x1000) == K_ERR_TIMEOUT);
    assert(prot_domain_query_region(a, 0x3000, NULL, NULL) == K_OK);
    test_answer_after = 0U;
    test_answer(); /* the late answer changes nothing */
    test_cpu = 0;
    assert(hw_rights(0x3000) == 1);
    test_cpu = 1;
    assert(prot_domain_protect_region(a, 0x3000, 0x1000, 1) == K_OK);
    /* A new region reaches the other CPU, at the latest with its answer */
    test_ipis = 0;
    assert(prot_domain_map_region(a, 0x7000, 0x7000, 0x1000, 1) == K_OK);
    test_answer_after = 1000000U;
    assert(prot_domain_map_region(a, 0xB000, 0xB000, 0x1000, 3) == K_OK);
    assert(test_ipis == 2U);
    test_cpu = 0;
    assert(hw_rights(0x7000) == 1 && hw_rights(0xB000) == -1);
    test_cpu = 1;
    test_answer_after = 0U;
    test_answer();
    test_cpu = 0;
    assert(hw_rights(0x7000) == 1 && hw_rights(0xB000) == 3);
    test_cpu = 1;
    assert(prot_domain_unmap_region(a, 0x7000, 0x1000) == K_OK);
    assert(prot_domain_unmap_region(a, 0xB000, 0x1000) == K_OK);
    /* and leaving a domain that is not loaded here changes nothing */
    assert(prot_domain_deactivate(a) == K_OK);
    test_cpu = 0;
    assert(hw_rights(0x3000) == 1);

    /* Once the CPU has left the domain, any other one may change it */
    assert(prot_domain_deactivate(a) == K_OK);
    assert(hw_rights(0x3000) == -1);
    test_cpu = 1;
    test_ipis = 0;
    assert(prot_domain_unmap_region(a, 0x3000, 0x1000) == K_OK);
    assert(test_ipis == 0U); /* nobody to ask */
    test_cpu = 0;
    prot_domain_destroy(a);
}

void test_mpu_failed_activation_leaves_nothing_open(void) {
    printf("Running test_mpu_failed_activation_leaves_nothing_open...\n");
    prot_domain_t *a = NULL;
    assert(prot_domain_create(&a) == K_OK);
    assert(prot_domain_map_region(a, 0x1000, 0x1000, 0x1000, 1) == K_OK);
    assert(prot_domain_map_region(a, 0x3000, 0x3000, 0x1000, 1) == K_OK);
    mpu_fail_program_at = 2;
    assert(prot_domain_activate(a) == K_ERR_DENIED);
    assert(hw_rights(0x1000) == -1);
    assert(hw_rights(0x3000) == -1);
    prot_domain_destroy(a);
}

void test_mpu_refuses_translation(void) {
    printf("Running test_mpu_refuses_translation...\n");
    prot_domain_t *a = NULL;
    assert(prot_domain_create(&a) == K_OK);
    assert(prot_domain_map_region(a, 0x1000, 0x2000, 0x1000, 1) == K_ERR_INVALID_ARG);
    assert(prot_domain_map_region(a, 0x1000, 0x1000, 0, 1) == K_ERR_INVALID_ARG);
    assert(prot_domain_map_region(a, UINTPTR_MAX - 0xFFF, UINTPTR_MAX - 0xFFF, 0x2000, 1) ==
           K_ERR_INVALID_ARG);
    prot_domain_destroy(a);
}

void test_dispatch_invariance(void) {
    printf("Running test_dispatch_invariance...\n");
    reset_counters();

    // 1. Create a MMU_FULL domain
    mock_backend_kind = HAL_MM_BACKEND_MMU_FULL;
    prot_domain_init();
    prot_domain_t* dom_full = NULL;
    int ret = prot_domain_create(&dom_full);
    assert(ret == K_OK);

    // 2. Change active backend to MMU_LITE
    mock_backend_kind = HAL_MM_BACKEND_MMU_LITE;
    prot_domain_init();
    prot_domain_t* dom_lite = NULL;
    ret = prot_domain_create(&dom_lite);
    assert(ret == K_OK);

    // 3. Verify they still route to their own specific backend_ops
    assert(dom_full->ops->map_region != dom_lite->ops->map_region);

    ret = prot_domain_map_region(dom_full, 0x1000, 0x2000, 4096, 0);
    assert(ret == K_OK);
    // dom_full should have routed via mmu_full ops
    assert(dom_full->mode == PROT_MODE_MMU_FULL);

    prot_domain_destroy(dom_full);
    prot_domain_destroy(dom_lite);
    printf("test_dispatch_invariance passed!\n");
}

void test_prot_domain_fail_closed(void) {
    printf("Running test_prot_domain_fail_closed...\n");

    // 1. prot_domain_activate(NULL) must fail closed with K_ERR_INVALID_ARG
    int ret = prot_domain_activate(NULL);
    assert(ret == K_ERR_INVALID_ARG);

    // 2. Domain with NULL ops or NULL activate pointer must fail closed with K_ERR_UNSUPPORTED
    prot_domain_t dummy_no_ops = { .mode = PROT_MODE_NONE, .ops = NULL, .backend_state = NULL };
    assert(prot_domain_activate(&dummy_no_ops) == K_ERR_UNSUPPORTED);

    prot_domain_ops_t dummy_ops = { .activate = NULL };
    prot_domain_t dummy_null_act = { .mode = PROT_MODE_NONE, .ops = &dummy_ops, .backend_state = NULL };
    assert(prot_domain_activate(&dummy_null_act) == K_ERR_UNSUPPORTED);

    // 3. MPU domain creation and activation without active_hal_mpu must fail closed
    mock_backend_kind = HAL_MM_BACKEND_MPU_ONLY;
    hal_mpu_register_ops(NULL);
    prot_domain_init();

    prot_domain_t* mpu_dom = NULL;
    ret = prot_domain_create(&mpu_dom);
    assert(ret == K_ERR_UNSUPPORTED); // Creation fails closed without hardware ops
    assert(mpu_dom == NULL);

    // Now register ops, create domain, then simulate hardware unregistration/absence
    hal_mpu_register_ops(&mock_hal_mpu_ops);
    ret = prot_domain_create(&mpu_dom);
    assert(ret == K_OK);
    assert(mpu_dom != NULL);

    // Remove hardware ops before activation
    hal_mpu_register_ops(NULL);
    ret = prot_domain_activate(mpu_dom);
    assert(ret == K_ERR_UNSUPPORTED); // Activation fails closed without backend

    // Restore hardware ops, test successful activation
    hal_mpu_register_ops(&mock_hal_mpu_ops);
    ret = prot_domain_activate(mpu_dom);
    assert(ret == K_OK);
    prot_domain_destroy(mpu_dom);

    // 4. MMU_FULL activation fail closed when active_mem_protect is missing
    mock_backend_kind = HAL_MM_BACKEND_MMU_FULL;
    prot_domain_init();
    prot_domain_t* full_dom = NULL;
    ret = prot_domain_create(&full_dom);
    assert(ret == K_OK);

    active_mem_protect = NULL;
    ret = prot_domain_activate(full_dom);
    assert(ret == K_ERR_UNSUPPORTED); // Fails closed!

    active_mem_protect = &mock_mem_protect;
    mock_set_root_calls = 0;
    ret = prot_domain_activate(full_dom);
    assert(ret == K_OK);
    assert(mock_set_root_calls == 1);
    prot_domain_destroy(full_dom);

    // 5. MMU_LITE activation fail closed when active_mem_protect is missing
    mock_backend_kind = HAL_MM_BACKEND_MMU_LITE;
    prot_domain_init();
    prot_domain_t* lite_dom = NULL;
    ret = prot_domain_create(&lite_dom);
    assert(ret == K_OK);

    active_mem_protect = NULL;
    ret = prot_domain_activate(lite_dom);
    assert(ret == K_ERR_UNSUPPORTED); // Fails closed!

    active_mem_protect = &mock_mem_protect;
    mock_set_root_calls = 0;
    ret = prot_domain_activate(lite_dom);
    assert(ret == K_OK);
    assert(mock_set_root_calls == 1);
    prot_domain_destroy(lite_dom);

    printf("test_prot_domain_fail_closed passed!\n");
}

int main(void) {
    test_mmu_full_truth();
    test_page_tables_are_charged();
    test_mmu_lite_truth();
    test_mpu_truth();
    test_mpu_changes_reach_hardware_at_once();
    test_mpu_failed_activation_leaves_nothing_open();
    test_mpu_refuses_translation();
    test_dispatch_invariance();
    test_prot_domain_fail_closed();
    printf("All backend-truth protection domain tests passed successfully!\n");
    return 0;
}
