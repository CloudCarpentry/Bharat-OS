#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "arch/arch_caps.h"
#include "atomic.h"
#include "bharat_config.h"
#include "capability/cap_access.h"
#include "debug/mm_invariants.h"
#include "hal/hal.h"
#include "hal/hal_pt.h"
#include "../sched/long_work_stub.h"
#include "aspace_change_stub.h"
#include "mm/aspace.h"
#include "mm/demand_region.h"
#include "hal/hal_mm.h"
#include "mm/fault.h"
#include "mm/mem_account.h"
#include "mm/numa_policy.h"
#include "mm/physmap.h"
#include "mm/tlb.h"
#include "mm/user_range.h"
#include "mm/vm_mapping.h"
#include "sched/sched.h"

/* Built twice: with and without BHARAT_ENABLE_DEMAND_PAGING */

#define RW (VM_PROT_USER | VM_PROT_READ | VM_PROT_WRITE)
#define BASE 0x10000U
#define AT(page) (BASE + (page) * PAGE_SIZE)
#define PAGES 48U

/* ---- Physical memory: PAGES pages, of which a freed one stays dirty ---- */

static uint8_t g_memory[PAGES][PAGE_SIZE] __attribute__((aligned(PAGE_SIZE)));
static page_t g_pages[PAGES];
static bool g_in_use[PAGES];
static uint32_t g_free_pages = PAGES;

static uint32_t index_of(phys_addr_t physical) {
    const uintptr_t offset = (uintptr_t)physical - (uintptr_t)g_memory;
    assert(offset < sizeof(g_memory) && offset % PAGE_SIZE == 0U);
    return (uint32_t)(offset / PAGE_SIZE);
}

phys_addr_t mm_alloc_page_policy_at(const numa_affinity_t *policy, uintptr_t addr) {
    (void)policy; (void)addr;
    for (uint32_t i = 0; i < PAGES; ++i) {
        if (g_in_use[i]) continue;
        g_in_use[i] = true;
        --g_free_pages;
        bh_refcount_init(&g_pages[i].ref_count, 1);
        memset(g_memory[i], 0xEE, PAGE_SIZE);
        return (phys_addr_t)(uintptr_t)g_memory[i];
    }
    return 0;
}

/* ---- The page tables of the address space, and the TLB ---- */

typedef struct { uintptr_t physical; uint32_t prot; } entry_t;
static entry_t g_table[PAGES + 4U];
static entry_t g_copy_table[PAGES + 4U]; /* of the space that gets a copy */
static const prot_domain_t *g_copy_domain;
static bool g_map_fails;
static bool g_flush_fails;
static uint32_t g_flushes;
static uint32_t g_unmaps; /* each of them may wait for all CPUs */
static bool g_stale; /* a CPU may still use an entry that has been taken away */
static bool g_stale_page[PAGES]; /* the page that it leads to */
static bool g_has_contents; /* new pages take the place of others */

static entry_t *entry_of(const prot_domain_t *domain, uintptr_t vaddr) {
    assert(vaddr >= BASE && vaddr < AT(PAGES + 4U) && vaddr % PAGE_SIZE == 0U);
    return &(domain && domain == g_copy_domain ? g_copy_table : g_table)[(vaddr - BASE) / PAGE_SIZE];
}
static entry_t *entry_at(uintptr_t vaddr) { return entry_of(NULL, vaddr); }

int prot_domain_map_region(prot_domain_t *domain, uintptr_t vaddr, uintptr_t paddr, size_t size,
                           uint32_t flags) {
    assert(size == PAGE_SIZE && g_in_use[index_of(paddr)]);
    for (uint32_t i = 0; !g_has_contents && domain != g_copy_domain && i < PAGE_SIZE; ++i)
        assert(((uint8_t *)paddr)[i] == 0U);
    if (g_has_contents && !g_flush_fails && domain != g_copy_domain) assert(!g_stale); /* one page at an address at a time */
    if (g_map_fails) return K_ERR_QUOTA_EXCEEDED;
    assert((entry_of(domain, vaddr)->prot & VM_PROT_USER) == 0U);
    if (domain != g_copy_domain && entry_of(domain, vaddr)->physical != 0U) g_stale = true;
    *entry_of(domain, vaddr) = (entry_t){.physical = paddr, .prot = flags};
    return K_OK;
}
int prot_domain_unmap_region(prot_domain_t *domain, uintptr_t vaddr, size_t size) {
    assert(size != 0U && size % PAGE_SIZE == 0U);
    for (size_t at = 0U; at < size; at += PAGE_SIZE)
        if (entry_of(domain, vaddr + at)->physical == 0U) return K_ERR_VM_UNMAPPED;
    for (size_t at = 0U; at < size; at += PAGE_SIZE) {
        g_stale_page[index_of(entry_of(domain, vaddr + at)->physical)] = true;
        *entry_of(domain, vaddr + at) = (entry_t){0};
    }
    ++g_unmaps;
    g_stale = true;
    return K_OK;
}
int prot_domain_protect_region(prot_domain_t *domain, uintptr_t vaddr, size_t size,
                               uint32_t flags) {
    assert(size == PAGE_SIZE && entry_of(domain, vaddr)->physical != 0U);
    entry_of(domain, vaddr)->prot = flags;
    g_stale = g_stale_page[index_of(entry_of(domain, vaddr)->physical)] = true;
    return K_OK;
}
int prot_domain_query_region(prot_domain_t *domain, uintptr_t vaddr, uintptr_t *paddr,
                             uint32_t *flags) {
    if (entry_of(domain, vaddr)->physical == 0U) return K_ERR_VM_UNMAPPED;
    *paddr = entry_of(domain, vaddr)->physical;
    *flags = entry_of(domain, vaddr)->prot;
    return K_OK;
}
static void forget_stale(void) {
    g_stale = false;
    memset(g_stale_page, 0, sizeof(g_stale_page));
}
int tlb_invalidate_all(vm_aspace_t *as, uintptr_t va, size_t len, tlb_inv_kind_t kind) {
    (void)va; (void)len; (void)kind;
    assert(as->lock.locked.value == 0); /* the other CPUs may be waiting for it */
    if (g_flush_fails) return K_ERR_TIMEOUT;
    ++g_flushes;
    forget_stale();
    return 0;
}
int tlb_invalidate_changed(vm_aspace_t *as, uintptr_t va, size_t len, tlb_inv_kind_t kind) {
    return tlb_invalidate_all(as, va, len, kind);
}

void mm_free_page(phys_addr_t physical) {
    const uint32_t i = index_of(physical);
    bool is_last = false;
    assert(g_in_use[i] && g_pages[i].object_id == 0U);
    assert(bh_refcount_dec_and_test(&g_pages[i].ref_count, &is_last) == K_OK);
    if (!is_last) return;
    assert(!g_stale_page[i]); /* another CPU could still write to it */
    for (uint32_t e = 0; e < PAGES + 4U; ++e) assert(g_table[e].physical != (uintptr_t)physical);
    g_in_use[i] = false;
    ++g_free_pages;
}
page_t *phys_to_page(phys_addr_t physical) { return &g_pages[index_of(physical)]; }
phys_addr_t page_to_phys(page_t *page) {
    return (phys_addr_t)(uintptr_t)g_memory[page - g_pages];
}
void *physmap_phys_to_virt(phys_addr_t physical) { return (void *)(uintptr_t)physical; }
phys_addr_t physmap_virt_to_phys(const void *virt) { return (phys_addr_t)(uintptr_t)virt; }

static size_t g_code_bytes;
static uint32_t g_code_published;
void hal_cpu_write_back_code(const void *start, size_t size) { (void)start; g_code_bytes += size; }
static bool g_code_was_in_use;
void hal_cpu_publish_code(bool in_use) {
    ++g_code_published;
    g_code_was_in_use = in_use;
}

/* ---- Everything else ---- */

static address_space_t *g_space;
static bool g_away;
static uint32_t g_went_home;

static hal_pt_ops_t g_no_pt_ops; /* the pages here come through the protection domain */
hal_pt_ops_t *active_hal_pt = &g_no_pt_ops;
struct mm_debug_stats mm_stats;
void *kmalloc(size_t size) { /* not cleared, as in the kernel */
    void *memory = malloc(size);
    return memory ? memset(memory, 0xEE, size) : NULL;
}
void kfree(void *ptr) { free(ptr); }
void console_log(console_log_level_t level, const char *fmt, ...) { (void)level; (void)fmt; }
void arch_cpu_relax(void) {}
arch_caps_t arch_get_caps(void) { return (arch_caps_t){0}; }
bh_thread_t *sched_current_thread(void) { return NULL; }
address_space_t *sched_current_aspace(void) { return g_space; }
bool sched_kernel_work_is_away(void) { return g_away; }
kstatus_t sched_begin_kernel_work(void) {
    ++g_went_home;
    g_away = false;
    return K_OK;
}
phys_addr_t vmm_get_kernel_root(void) { return 0x1000; }
void hal_pt_init(void) {}
void mpu_user_window_release(address_space_t *aspace) { (void)aspace; }
void pmm_free_page(void *page) { (void)page; abort(); }

int prot_domain_create(prot_domain_t **out) {
    *out = calloc(1, sizeof(**out));
    (*out)->mode = PROT_MODE_MMU_FULL;
    (*out)->backend_state = (void *)0x1000;
    return K_OK;
}
/* No CPU uses the address space any more */
void prot_domain_destroy(prot_domain_t *domain) { free(domain); }
kstatus_t prot_domain_set_account(prot_domain_t *domain, struct mem_account *account) {
    (void)domain; (void)account;
    return K_OK;
}

/* ---- The tests ---- */

static mem_account_t *g_account;
static size_t g_idle; /* what an empty address space costs */

static void begin(void) {
    memset(g_table, 0, sizeof(g_table));
    g_account = mem_account_create(1U << 20);
    assert(aspace_create(&g_space, 0U) == K_OK);
    assert(!g_space->changer && !g_space->change_awaited);
    g_space->user_base = BASE;
    g_space->user_limit = AT(PAGES + 4U) - 1U;
    assert(aspace_set_account(g_space, g_account) == K_OK);
    g_idle = g_account->used;
}

static void end(void) {
    memset(g_table, 0, sizeof(g_table)); /* the tables go with the address space */
    assert(aspace_destroy(g_space) == K_OK);
    assert(g_free_pages == PAGES && g_account->used == 0U && g_account->refs == 1U);
    mem_account_put(g_account);
}

static vm_region_t *reserve(uint32_t first, uint32_t count) {
    vm_region_t *region = NULL;
    assert(demand_region_reserve(g_space, AT(first), count * PAGE_SIZE, RW, VM_MAP_FIXED,
                                 VM_INHERIT_NONE, &region) == K_OK);
    return region;
}

/* Regions of private memory do not touch each other, so a program that runs over the end of
 * one faults. */
static void test_free_range(void) {
    begin();
    const uintptr_t space_end = (uintptr_t)(g_space->user_limit + 1U) & ~(uintptr_t)(PAGE_SIZE - 1U);
    uintptr_t base = 0;
    assert(vm_find_free_range(g_space, 1U, &base) == K_OK && base == space_end - 2U * PAGE_SIZE);

    /* Below the last region, if there is not enough above it */
    vm_region_t *region = NULL;
    assert(aspace_region_reserve(g_space, space_end - 3U * PAGE_SIZE, PAGE_SIZE, RW, 0U,
                                 VM_INHERIT_NONE, &region) == K_OK);
    assert(vm_find_free_range(g_space, 2U * PAGE_SIZE, &base) == K_OK &&
           base == space_end - 6U * PAGE_SIZE);
    /* In a gap that fits exactly, with a free page on each side */
    assert(aspace_region_reserve(g_space, space_end - 8U * PAGE_SIZE, PAGE_SIZE, RW, 0U,
                                 VM_INHERIT_NONE, &region) == K_OK);
    assert(vm_find_free_range(g_space, 2U * PAGE_SIZE, &base) == K_OK &&
           base == space_end - 6U * PAGE_SIZE);
    assert(vm_find_free_range(g_space, 2U * PAGE_SIZE + 1U, &base) == K_OK &&
           base == space_end - 12U * PAGE_SIZE);

    assert(vm_find_free_range(g_space, space_end - (uintptr_t)g_space->user_base, &base) ==
           K_ERR_NO_MEMORY);
    assert(vm_find_free_range(g_space, (size_t)-1, &base) == K_ERR_INVALID_ARG);
    assert(vm_find_free_range(g_space, 0U, &base) == K_ERR_INVALID_ARG);
    end();
}

/* Where the kernel has something of its own */
static hal_mm_range_t g_kernel_ranges[2];
static size_t g_kernel_range_count;

size_t hal_mm_kernel_ranges(const hal_mm_range_t **out) {
    *out = g_kernel_ranges;
    return g_kernel_range_count;
}

/* A program gets no memory there, neither when it names the place nor when it does not. */
static void test_kernel_ranges(void) {
    begin();
    const uintptr_t space_end = (uintptr_t)(g_space->user_limit + 1U) & ~(uintptr_t)(PAGE_SIZE - 1U);
    const uintptr_t low = AT(4U);
    const uintptr_t high = space_end - 6U * PAGE_SIZE;
    g_kernel_ranges[0] = (hal_mm_range_t){low, low + 2U * PAGE_SIZE};
    g_kernel_ranges[1] = (hal_mm_range_t){high, high + 4U * PAGE_SIZE};
    g_kernel_range_count = 2U;

    vm_region_t *region = NULL;
    const uintptr_t refused[] = {low - PAGE_SIZE, low, low + PAGE_SIZE, high};
    for (size_t i = 0; i < sizeof(refused) / sizeof(refused[0]); ++i) {
        assert(demand_region_reserve(g_space, refused[i], 2U * PAGE_SIZE, RW, VM_MAP_FIXED,
                                     VM_INHERIT_NONE, &region) == K_ERR_DENIED);
        assert(aspace_region_attach(g_space, refused[i], 2U * PAGE_SIZE, RW, VM_MAP_FIXED,
                                    VM_INHERIT_NONE, NULL, 0U, &region) == K_ERR_DENIED);
    }
    assert(demand_region_reserve(g_space, low - 2U * PAGE_SIZE, 2U * PAGE_SIZE, RW, VM_MAP_FIXED,
                                 VM_INHERIT_NONE, &region) == K_OK);
    assert(demand_region_reserve(g_space, low + 2U * PAGE_SIZE, PAGE_SIZE, RW, VM_MAP_FIXED,
                                 VM_INHERIT_NONE, &region) == K_OK);

    uintptr_t base = 0;
    assert(vm_find_free_range(g_space, PAGE_SIZE, &base) == K_OK && base == high - 2U * PAGE_SIZE);
    /* Past its own region, the kernel's range and one more region of its own */
    assert(aspace_find_free_from(g_space, low - PAGE_SIZE, PAGE_SIZE, &base) == K_OK &&
           base == low + 3U * PAGE_SIZE);
    assert(aspace_find_free_from(g_space, 0U, 2U * PAGE_SIZE, &base) == K_OK && base == AT(0U));
    assert(aspace_find_free_from(g_space, AT(0U), (PAGES - 7U) * PAGE_SIZE, &base) ==
           K_ERR_NO_MEMORY);
    g_kernel_range_count = 0U;
    end();
}

static vm_fault_result_t touch(uintptr_t address, uint32_t access) {
    const vm_fault_event_t event = {.aspace = g_space, .fault_addr = address, .access = access};
    return vm_handle_fault(&event);
}

static const address_space_t *g_copy_space; /* or NULL */

static uint32_t tables_of(const address_space_t *aspace) {
    uint32_t count = 0U;
#if defined(BHARAT_COPY_ON_WRITE)
    if (aspace)
        for (const list_head_t *node = aspace->shared.next; node != &aspace->shared;
             node = node->next) ++count;
#endif
    return count;
}

/* Without the tables of shared pages */
static uint32_t used_pages(void) {
    return PAGES - g_free_pages - tables_of(g_space) - tables_of(g_copy_space);
}

static void test_reserve_is_checked(void) {
    begin();
    vm_region_t *region = NULL;
    const uint32_t wx = RW | VM_PROT_EXEC;
    assert(demand_region_reserve(g_space, AT(0), PAGE_SIZE, wx, 0U, VM_INHERIT_NONE, &region) ==
           K_ERR_VM_PROT);
    assert(demand_region_reserve(g_space, AT(0) - PAGE_SIZE, PAGE_SIZE, RW, 0U, VM_INHERIT_NONE,
                                 &region) == K_ERR_INVALID_ARG);
    assert(demand_region_reserve(g_space, AT(PAGES), 5U * PAGE_SIZE, RW, 0U, VM_INHERIT_NONE,
                                 &region) == K_ERR_INVALID_ARG);
    assert(demand_region_reserve(g_space, AT(0), (size_t)-1, RW, 0U, VM_INHERIT_NONE, &region) ==
           K_ERR_INVALID_ARG);
    assert(demand_region_reserve(g_space, AT(0), 0U, RW, 0U, VM_INHERIT_NONE, &region) ==
           K_ERR_INVALID_ARG);
    g_space->prot_domain->mode = PROT_MODE_MPU_ONLY;
    assert(demand_region_reserve(g_space, AT(0), PAGE_SIZE, RW, 0U, VM_INHERIT_NONE, &region) ==
           K_ERR_UNSUPPORTED);
    g_space->prot_domain->mode = PROT_MODE_MMU_LITE;
    (void)reserve(0U, 2U);
    assert(demand_region_reserve(g_space, AT(1), PAGE_SIZE, RW, 0U, VM_INHERIT_NONE, &region) ==
           K_ERR_VM_ALREADY_MAPPED);
    end();
}

static void test_close_frees_after_the_flush(void) {
    begin();
    vm_region_t *region = reserve(0U, 4U);
    assert(touch(AT(1) + 5U, VM_FAULT_WRITE) == VM_FAULT_RESOLVED);
    assert(touch(AT(3), VM_FAULT_READ) == VM_FAULT_RESOLVED);
    const uint32_t pages = used_pages();

    g_flush_fails = true;
    assert(demand_region_close(g_space, region) == K_ERR_TIMEOUT);
    assert(used_pages() == pages);
    assert(aspace_region_detach(g_space, AT(0)) == K_ERR_BUSY);
    /* It gets no page any more, and the kernel does not use it */
    assert(touch(AT(1), VM_FAULT_WRITE) == VM_FAULT_KILL);
    assert(mm_user_range_validate_current(AT(1), 8U, BH_USER_ACCESS_READ) != K_OK);
    assert(demand_region_protect(g_space, region, RW) == K_ERR_VM_UNMAPPED);
    g_flush_fails = false;
    assert(demand_region_close(g_space, region) == K_OK);
    assert(used_pages() == 0U);
    assert(aspace_region_detach(g_space, AT(0)) == K_OK && g_account->used == g_idle);
    assert(touch(AT(1), VM_FAULT_WRITE) == VM_FAULT_KILL);
    end();
}

/* munmap() and mprotect() of a Linux program name any part of what mmap() gave it */
static void test_linux_style_parts(void) {
    begin();
    const vm_map_request_t request = {.hint = AT(0), .length = 6U * PAGE_SIZE - 100U, .prot = RW,
                                      .type = VM_MAP_TYPE_ANON};
    uintptr_t result = 0U;
    assert(vm_map_region(g_space, &request, &result) == K_OK && result == AT(0));
    for (uint32_t i = 0; i < 6U; ++i)
        assert(touch(AT(i), VM_FAULT_WRITE) == VM_FAULT_RESOLVED);
    assert(used_pages() == 6U);
    ((uint8_t *)entry_at(AT(4))->physical)[7] = 0x44U;

    g_flush_fails = true;
    assert(vm_unmap_region(g_space, AT(1), 2U * PAGE_SIZE) == K_ERR_TIMEOUT);
    assert(used_pages() == 6U);
    g_flush_fails = false;
    assert(vm_unmap_region(g_space, AT(1), 2U * PAGE_SIZE) == K_OK);
    assert(used_pages() == 4U && g_space->region_count == 2U);
    assert(touch(AT(1), VM_FAULT_READ) == VM_FAULT_KILL);
    assert(entry_at(AT(4))->physical != 0U);
    assert(((uint8_t *)entry_at(AT(4))->physical)[7] == 0x44U);

    assert(vm_protect_region(g_space, AT(4), PAGE_SIZE, VM_PROT_USER | VM_PROT_READ) == K_OK);
    assert((entry_at(AT(3))->prot & VM_PROT_WRITE) != 0U);
    assert((entry_at(AT(4))->prot & VM_PROT_WRITE) == 0U && !g_stale);
    assert((entry_at(AT(5))->prot & VM_PROT_WRITE) != 0U);
    assert(touch(AT(4), VM_FAULT_WRITE) == VM_FAULT_KILL);
    assert(vm_protect_region(g_space, AT(4), PAGE_SIZE, RW | VM_PROT_EXEC) == K_ERR_VM_PROT);

    assert(vm_unmap_region(g_space, AT(0), 6U * PAGE_SIZE) == K_OK);
    assert(used_pages() == 0U && g_space->region_count == 0U && g_account->used == g_idle);
    end();
}

/* Pages that follow each other are taken away together */
static void test_pages_go_together(void) {
    begin();
    vm_region_t *region = NULL;
    assert(demand_region_reserve(g_space, AT(0), 6U * PAGE_SIZE, RW, 0U, VM_INHERIT_NONE,
                                 &region) == K_OK);
    for (uint32_t i = 0; i < 6U; ++i)
        assert(touch(AT(i), VM_FAULT_WRITE) == VM_FAULT_RESOLVED);
    g_unmaps = 0U;
    assert(vm_unmap_region(g_space, AT(2), PAGE_SIZE) == K_OK && g_unmaps == 1U);
    g_unmaps = 0U;
    assert(vm_unmap_region(g_space, AT(0), 6U * PAGE_SIZE) == K_OK && g_unmaps == 2U);
    assert(used_pages() == 0U && g_account->used == g_idle);
    end();
}

/* While the thread that removes a program lets others run, they find nothing to use or to free */
static void others_find_nothing(void) {
    assert(aspace_lookup_region(g_space, AT(0)) == NULL);
    assert(aspace_destroy(g_space) == K_ERR_BUSY);
}

static void test_removal_pauses(void) {
    begin();
    vm_region_t *region = NULL;
    assert(demand_region_reserve(g_space, AT(0), 16U * PAGE_SIZE, RW, 0U, VM_INHERIT_NONE,
                                 &region) == K_OK);
    for (uint32_t i = 0; i < 16U; ++i)
        assert(touch(AT(i), VM_FAULT_WRITE) == VM_FAULT_RESOLVED);
    g_long_work_pauses = 0U;
    g_in_long_work_pause = others_find_nothing;
    end();
    g_in_long_work_pause = NULL;
    assert(g_long_work_pauses == 3U); /* after each 8 pages, and after the region */
}

/* A program changes much memory. Its other threads run meanwhile and touch memory, but change no
 * region. */
static uint32_t g_other_page; /* of another region, which they write to */
static void others_go_on(void) {
    assert(g_changes != 0U);
    assert(demand_region_fill(g_space, aspace_lookup_region(g_space, AT(g_other_page)),
                              AT(g_other_page), VM_PROT_WRITE) == K_OK);
}
static void others_miss_what_goes(void) {
    others_go_on();
    assert(touch(AT(0), VM_FAULT_WRITE) == VM_FAULT_KILL);
}

static uint32_t pauses_of(void (*others)(void), kstatus_t (*change)(void)) {
    g_long_work_pauses = 0U;
    g_in_long_work_pause = others;
    assert(change() == K_OK && g_changes == 0U);
    g_in_long_work_pause = NULL;
    return g_long_work_pauses;
}

static uint32_t g_many = 12U; /* more than are done in one piece */
static kstatus_t map_many(void) {
    const vm_map_request_t request = {.hint = AT(0), .length = g_many * PAGE_SIZE, .prot = RW,
                                      .type = VM_MAP_TYPE_ANON};
    uintptr_t result = 0U;
    return vm_map_region(g_space, &request, &result);
}
static kstatus_t protect_many(void) {
    return vm_protect_region(g_space, AT(0), g_many * PAGE_SIZE, VM_PROT_USER | VM_PROT_READ);
}
static kstatus_t unmap_many(void) { return vm_unmap_region(g_space, AT(0), g_many * PAGE_SIZE); }
static kstatus_t fill_many(void) {
    return mm_user_range_validate_current(AT(0), g_many * PAGE_SIZE, BH_USER_ACCESS_WRITE);
}

static void test_large_changes_pause(void) {
    begin();
    g_other_page = g_many + 1U;
    (void)reserve(g_other_page, 1U);
#ifdef BHARAT_ENABLE_DEMAND_PAGING
    assert(pauses_of(others_go_on, map_many) == 0U);
#else
    assert(pauses_of(others_go_on, map_many) == 1U);
#endif
    /* Whoever only uses the memory has nothing that keeps the region during a pause */
    assert(pauses_of(NULL, fill_many) == 0U && used_pages() >= g_many);
    assert(pauses_of(others_go_on, protect_many) == 1U && !g_stale);
    for (uint32_t i = 0U; i < g_many; ++i)
        assert((entry_at(AT(i))->prot & VM_PROT_WRITE) == 0U);
    assert(pauses_of(others_miss_what_goes, unmap_many) == 1U);
    assert(used_pages() == 1U && g_space->region_count == 1U);

    /* Pages that do not follow each other take a flush each, so the pauses come sooner */
#ifdef BHARAT_ENABLE_DEMAND_PAGING
    assert(map_many() == K_OK);
    for (uint32_t i = g_many; i > 0U; --i)
        assert(touch(AT(i - 1U), VM_FAULT_WRITE) == VM_FAULT_RESOLVED);
    assert(pauses_of(others_miss_what_goes, unmap_many) == 2U && used_pages() == 1U);
#endif
    end();
}

#ifdef BHARAT_ENABLE_DEMAND_PAGING
static void test_pages_come_with_the_touch(void) {
    begin();
    vm_region_t *region = reserve(0U, PAGES + 4U); /* more than there is */
    const size_t reserved = g_account->used;
    assert(used_pages() == 0U);

    assert(touch(AT(2) + 17U, VM_FAULT_WRITE) == VM_FAULT_RESOLVED);
    assert(used_pages() == 1U && g_account->used == reserved + PAGE_SIZE);
    assert(entry_at(AT(2))->prot == RW);
    /* A page that is read first can be written later without another fault */
    assert(touch(AT(3), VM_FAULT_READ) == VM_FAULT_RESOLVED && entry_at(AT(3))->prot == RW);

    /* Two CPUs touch the same page. The second finds it, and nothing is lost. */
    ((uint8_t *)entry_at(AT(2))->physical)[17] = 0x5AU;
    const uint32_t flushes = g_flushes;
    assert(touch(AT(2), VM_FAULT_READ) == VM_FAULT_RESOLVED);
    assert(used_pages() == 2U && g_flushes == flushes + 1U);
    assert(((uint8_t *)entry_at(AT(2))->physical)[17] == 0x5AU);

    /* What the region does not allow gets no page */
    assert(touch(AT(4), VM_FAULT_EXEC) == VM_FAULT_KILL);
    assert(demand_region_protect(g_space, region, VM_PROT_USER | VM_PROT_READ) == K_OK);
    assert((entry_at(AT(2))->prot & VM_PROT_WRITE) == 0U && !g_stale);
    assert(touch(AT(5), VM_FAULT_WRITE) == VM_FAULT_KILL && used_pages() == 2U);
    assert(touch(AT(5), VM_FAULT_READ) == VM_FAULT_RESOLVED && used_pages() == 3U);

    /* Other CPUs may still have older instructions of a running program */
    g_code_was_in_use = false;
    assert(demand_region_protect(g_space, region, VM_PROT_USER | VM_PROT_READ | VM_PROT_EXEC) ==
           K_OK);
    assert(g_code_was_in_use);
    end();
}

static void test_no_memory(void) {
    begin();
    (void)reserve(0U, PAGES + 4U);
    const size_t reserved = g_account->used;
    g_account->limit = reserved + 2U * PAGE_SIZE;
    assert(touch(AT(0), VM_FAULT_WRITE) == VM_FAULT_RESOLVED);
    g_map_fails = true; /* no page table */
    assert(touch(AT(1), VM_FAULT_WRITE) == VM_FAULT_KILL);
    g_map_fails = false;
    assert(used_pages() == 1U && g_account->used == reserved + PAGE_SIZE);
    /* The kernel says so before it does anything */
    assert(mm_user_range_validate_current(AT(0), 3U * PAGE_SIZE, BH_USER_ACCESS_WRITE) ==
           K_ERR_QUOTA_EXCEEDED);
    assert(used_pages() == 2U);
    assert(touch(AT(2), VM_FAULT_WRITE) == VM_FAULT_KILL);

    g_account->limit = 1U << 20;
    for (uint32_t i = 2U; i < PAGES; ++i)
        assert(touch(AT(i), VM_FAULT_WRITE) == VM_FAULT_RESOLVED);
    const size_t full = g_account->used;
    assert(touch(AT(PAGES), VM_FAULT_WRITE) == VM_FAULT_KILL && g_account->used == full);
    end();
}

static void test_kernel_touches_first(void) {
    begin();
    (void)reserve(1U, 3U);
    /* across two pages, at home */
    assert(mm_user_range_validate_current(AT(2) - 4U, 8U, BH_USER_ACCESS_WRITE) == K_OK);
    assert(used_pages() == 2U && demand_page_is_present(g_space, AT(1)) &&
           demand_page_is_present(g_space, AT(2)));
    /* Away from home it goes home only for a page that is missing */
    g_away = true;
    g_went_home = 0U;
    assert(mm_user_range_validate_current(AT(2) - 4U, 8U, BH_USER_ACCESS_WRITE) == K_OK);
    assert(g_went_home == 0U);
    assert(mm_user_range_validate_current(AT(3) - 4U, 8U, BH_USER_ACCESS_READ) == K_OK);
    assert(g_went_home == 1U && used_pages() == 3U);
    end();
}

/* The kernel has mappings of its own in the address range of the program */
static void test_kernel_mapping_is_no_page(void) {
    begin();
    (void)reserve(0U, 4U);
    const entry_t kernels = {.physical = 0xABCD000U, .prot = VM_PROT_READ | VM_PROT_WRITE};
    *entry_at(AT(0)) = *entry_at(AT(1)) = kernels;
    assert(!demand_page_is_present(g_space, AT(0)));
    g_away = true;
    g_went_home = 0U;
    assert(mm_user_range_validate_current(AT(0), 8U, BH_USER_ACCESS_WRITE) == K_OK);
    assert(g_went_home == 1U && demand_page_is_present(g_space, AT(0)));
    assert(!g_stale); /* no CPU writes to the kernel's memory instead */

    g_flush_fails = true;
    assert(touch(AT(1), VM_FAULT_WRITE) == VM_FAULT_KILL);
    assert(!demand_page_is_present(g_space, AT(1)));
    g_flush_fails = false;
    assert(demand_region_protect(g_space, aspace_lookup_region(g_space, AT(0)), RW) == K_OK);
    assert(touch(AT(1), VM_FAULT_WRITE) == VM_FAULT_RESOLVED);
    assert(demand_region_close(g_space, aspace_lookup_region(g_space, AT(0))) == K_OK);
    assert(used_pages() == 0U);
    end();
}
#else
static void test_all_pages_come_at_once(void) {
    begin();
    vm_region_t *region = reserve(0U, 4U);
    assert(used_pages() == 4U);
    for (uint32_t i = 0; i < 4U; ++i) assert(entry_at(AT(i))->prot == RW);
    assert(demand_region_close(g_space, region) == K_OK);
    assert(aspace_region_detach(g_space, AT(0)) == K_OK);
    const size_t before = g_account->used;
    assert(demand_region_reserve(g_space, AT(0), (PAGES + 4U) * PAGE_SIZE, RW, 0U,
                                 VM_INHERIT_NONE, &region) == K_ERR_NO_MEMORY);
    g_account->limit = before + 4U * PAGE_SIZE;
    assert(demand_region_reserve(g_space, AT(0), 4U * PAGE_SIZE, RW, 0U, VM_INHERIT_NONE,
                                 &region) == K_ERR_QUOTA_EXCEEDED);
    assert(used_pages() == 0U && g_space->region_count == 0U && g_account->used == before);
    end();
}
#endif

static address_space_t *new_copy(void) {
    address_space_t *copy = NULL;
    assert(aspace_create(&copy, 0U) == K_OK);
    copy->user_base = g_space->user_base;
    copy->user_limit = g_space->user_limit;
    assert(aspace_set_account(copy, g_account) == K_OK);
    memset(g_copy_table, 0, sizeof(g_copy_table));
    g_copy_domain = copy->prot_domain;
    g_copy_space = copy;
    g_copy_table[5] = (entry_t){.physical = 0xABCD000U, .prot = VM_PROT_READ}; /* the kernel's */
    return copy;
}

static void drop_copy(address_space_t *copy) {
    memset(g_copy_table, 0, sizeof(g_copy_table));
    g_copy_domain = NULL;
    g_copy_space = NULL;
    assert(aspace_destroy(copy) == K_OK);
}

/* For fork() */
static void test_copy(void) {
    begin();
    vm_region_t *region = reserve(0U, 3U);
    assert(mm_user_range_validate_current(AT(0), 2U * PAGE_SIZE, BH_USER_ACCESS_WRITE) == K_OK);
    memset((void *)entry_at(AT(0))->physical, 0xA1, PAGE_SIZE);
    memset((void *)entry_at(AT(1))->physical, 0xA2, PAGE_SIZE);

    /* Code, as the loader of programs makes it: the region does not list its pages */
    vm_region_t *code = NULL;
    assert(aspace_region_reserve(g_space, AT(5), PAGE_SIZE, VM_PROT_USER | VM_PROT_READ | VM_PROT_EXEC,
                                 VM_MAP_FIXED, VM_INHERIT_NONE, &code) == K_OK);
    code->region_flags |= VM_REGION_FLAG_OWNS_PAGES;
    const phys_addr_t loaded = mm_alloc_page_policy_at(NULL, 0U);
    assert(mem_account_charge(g_account, PAGE_SIZE) == K_OK);
    memset((void *)(uintptr_t)loaded, 0xC3, PAGE_SIZE);
    *entry_at(AT(5)) = (entry_t){.physical = (uintptr_t)loaded, .prot = code->prot};

    const uint32_t before = used_pages();
    const size_t paid = g_account->used;
    const uint32_t flushes = g_flushes;
    address_space_t *copy = new_copy();
    entry_at(AT(5))->prot = VM_PROT_READ; /* the program has no access to a page of its image */
    assert(demand_copy_memory(copy, g_space, DEMAND_COPY_NOW) == K_ERR_UNSUPPORTED);
    entry_at(AT(5))->prot = code->prot;
    drop_copy(copy);
    copy = new_copy();
    assert(demand_copy_memory(copy, g_space, DEMAND_COPY_NOW) == K_OK);
    assert(used_pages() == 2U * before && g_account->used > paid + before * PAGE_SIZE);
    assert(copy->region_count == 2U);
    assert(g_flushes == flushes); /* no CPU can remember anything of a new space */
    for (uint32_t page = 0; page < 6U; ++page) {
        const entry_t *from = entry_at(AT(page)), *to = &g_copy_table[page];
        assert((from->physical == 0U) == (to->physical == 0U) && from->prot == to->prot);
        if (from->physical == 0U) continue;
        assert(from->physical != to->physical &&
               memcmp((void *)from->physical, (void *)to->physical, PAGE_SIZE) == 0);
    }
    assert(g_code_bytes == PAGE_SIZE && g_code_published == 1U &&
           !g_code_was_in_use);

    /* Each changes on its own, and what is freed there stays here */
    memset((void *)g_copy_table[0].physical, 0xB1, PAGE_SIZE);
    assert(*(uint8_t *)entry_at(AT(0))->physical == 0xA1U);
    drop_copy(copy);
    assert(used_pages() == before && g_account->used == paid);

    /* No memory at any place in the middle: nothing is left of the copy */
    bool copied = false;
    for (size_t more = 0U; !copied; more += 64U) {
        copy = new_copy();
        g_account->limit = g_account->used + more;
        copied = demand_copy_memory(copy, g_space, DEMAND_COPY_NOW) == K_OK;
        g_account->limit = 1U << 20;
        drop_copy(copy);
        assert(used_pages() == before && g_account->used == paid);
    }
    copy = new_copy();
    g_map_fails = true;
    assert(demand_copy_memory(copy, g_space, DEMAND_COPY_NOW) == K_ERR_QUOTA_EXCEEDED);
    g_map_fails = false;
    drop_copy(copy);

    /* What belongs to a capability is not copied, and an MPU cannot show two programs different
     * memory at one address */
    vm_object_t object = {0};
    region->object = &object;
    copy = new_copy();
    assert(demand_copy_memory(copy, g_space, DEMAND_COPY_NOW) == K_ERR_UNSUPPORTED);
    region->object = NULL;
    drop_copy(copy);
    copy = new_copy();
    copy->prot_domain->mode = PROT_MODE_MPU_ONLY;
    assert(demand_copy_memory(copy, g_space, DEMAND_COPY_NOW) == K_ERR_UNSUPPORTED &&
           copy->region_count == 0U);
    drop_copy(copy);

    assert(used_pages() == before && g_account->used == paid);
    end(); /* the page of code goes with the others */
}

/* What a copy gets of single areas, in both ways of copying */
static void test_parts_left_out(void) {
    for (uint32_t way = 0U; way < 2U; ++way) {
        const demand_copy_t how = way == 0U ? DEMAND_COPY_NOW : DEMAND_COPY_ON_WRITE;
        begin();
        (void)reserve(0U, 4U);
        assert(mm_user_range_validate_current(AT(0), 4U * PAGE_SIZE, BH_USER_ACCESS_WRITE) == K_OK);
        for (uint32_t page = 0U; page < 4U; ++page)
            memset((void *)entry_at(AT(page))->physical, 0xA0 + (int)page, PAGE_SIZE);
        const uint32_t before = used_pages();
        const size_t paid = g_account->used;

        const uint32_t out = VM_REGION_FLAG_NOT_COPIED;
        const uint32_t empty = VM_REGION_FLAG_COPIED_EMPTY;
        assert(vm_choose_copied(g_space, AT(1) + 1U, PAGE_SIZE, out, 0U) == K_ERR_INVALID_ARG);
        assert(vm_choose_copied(g_space, AT(1), 0U, out, 0U) == K_ERR_INVALID_ARG);
        assert(vm_choose_copied(g_space, AT(1), (size_t)-1, out, 0U) == K_ERR_INVALID_ARG);
        assert(vm_choose_copied(g_space, AT(1), PAGE_SIZE, VM_REGION_FLAG_DEMAND, 0U) ==
               K_ERR_INVALID_ARG);
        assert(g_space->region_count == 1U);
        assert(vm_choose_copied(g_space, AT(1), PAGE_SIZE - 1U, out, 0U) == K_OK);
        /* Behind it there is nothing, but the part that is there has its zeros */
        assert(vm_choose_copied(g_space, AT(2), 4U * PAGE_SIZE, empty, 0U) == K_ERR_NOT_FOUND);
        assert(vm_choose_copied(g_space, AT(3), PAGE_SIZE, 0U, empty) == K_OK);

        address_space_t *copy = new_copy();
        assert(demand_copy_memory(copy, g_space, how) == K_OK);
        assert(copy->region_count == 3U && !aspace_lookup_region(copy, AT(1)) &&
               g_copy_table[1].physical == 0U);
        assert(*(uint8_t *)g_copy_table[0].physical == 0xA0U &&
               *(uint8_t *)g_copy_table[3].physical == 0xA3U);
        assert(demand_region_fill(copy, aspace_lookup_region(copy, AT(2)), AT(2), VM_PROT_WRITE) == K_OK);
        const uint8_t *zeros = (const uint8_t *)g_copy_table[2].physical;
        assert(zeros[0] == 0U && zeros[PAGE_SIZE - 1U] == 0U);
        assert(*(uint8_t *)entry_at(AT(2))->physical == 0xA2U &&
               *(uint8_t *)entry_at(AT(1))->physical == 0xA1U);
        /* A copy of the copy gets zeros too, and the area that is missing is free */
        assert((aspace_lookup_region(copy, AT(2))->region_flags & empty) != 0U);
        assert(demand_region_reserve(copy, AT(1), PAGE_SIZE, RW, VM_MAP_FIXED, VM_INHERIT_NONE, NULL) ==
               K_OK);
        drop_copy(copy);
        assert(used_pages() == before);

        /* Memory of a capability can be left out, and nothing takes its place */
        vm_object_t object = {0};
        vm_region_t *lent = aspace_lookup_region(g_space, AT(1));
        lent->object = &object;
        assert(vm_choose_copied(g_space, AT(0), 2U * PAGE_SIZE, empty, 0U) == K_ERR_INVALID_ARG);
        copy = new_copy();
        assert(demand_copy_memory(copy, g_space, how) == K_OK);
        drop_copy(copy);
        assert(vm_choose_copied(g_space, AT(1), PAGE_SIZE, 0U, out) == K_OK);
        copy = new_copy();
        assert(demand_copy_memory(copy, g_space, how) == K_ERR_UNSUPPORTED);
        lent->object = NULL;
        drop_copy(copy);
        assert(used_pages() == before && g_account->used >= paid);
        end();
    }
    address_space_t mpu = {0};
    prot_domain_t domain = {.mode = PROT_MODE_MPU_ONLY};
    assert(!demand_can_copy(&mpu, DEMAND_COPY_NOW));
    mpu.prot_domain = &domain;
    assert(!demand_can_copy(&mpu, DEMAND_COPY_NOW));
    domain.mode = PROT_MODE_MMU_LITE;
    assert(demand_can_copy(&mpu, DEMAND_COPY_NOW));
}

/* ---- Copy-on-write ---- */

static const entry_t *of_copy(uint32_t page) { return &g_copy_table[page]; }
static uint8_t byte_at(const entry_t *entry) { return *(uint8_t *)entry->physical; }
static bool is_writable(const entry_t *entry) { return (entry->prot & VM_PROT_WRITE) != 0U; }

static kstatus_t write_fault(address_space_t *aspace, uint32_t page) {
    return demand_region_fill(aspace, aspace_lookup_region(aspace, AT(page)), AT(page) + 8U,
                              VM_PROT_WRITE);
}

static address_space_t *share(void) {
    address_space_t *copy = new_copy();
    assert(demand_copy_memory(copy, g_space, DEMAND_COPY_ON_WRITE) == K_OK && !g_stale);
    return copy;
}

/* A region of three pages, of which the program used two */
static void begin_with_pages(void) {
    begin();
    (void)reserve(0U, 3U);
    assert(mm_user_range_validate_current(AT(0), 2U * PAGE_SIZE, BH_USER_ACCESS_WRITE) == K_OK);
    memset((void *)entry_at(AT(0))->physical, 0xA1, PAGE_SIZE);
    memset((void *)entry_at(AT(1))->physical, 0xA2, PAGE_SIZE);
    g_has_contents = true;
}

static void test_shared_until_written(void) {
    begin_with_pages();
    const uint32_t before = used_pages();
    const size_t paid = g_account->used;
    uint32_t flushes = g_flushes;
    address_space_t *copy = share();
    assert(tables_of(g_space) == 1U && tables_of(copy) == 1U);
    /* It costs no page, but is paid for, so that a write cannot fail for the limit */
    assert(used_pages() == before && g_account->used >= paid + before * PAGE_SIZE);
    assert(g_flushes == flushes + 1U);
    for (uint32_t page = 0U; page < before; ++page)
        assert(entry_at(AT(page))->physical == of_copy(page)->physical &&
               !is_writable(entry_at(AT(page))) && !is_writable(of_copy(page)));

    /* Reading leaves it so, also what the kernel reads */
    assert(mm_user_range_validate_current(AT(0), 1U, BH_USER_ACCESS_READ) == K_OK);
    g_away = true;
    g_went_home = 0U;
    assert(mm_user_range_validate_current(AT(0), 1U, BH_USER_ACCESS_READ) == K_OK && !g_went_home);
    assert(used_pages() == before);

    /* The kernel writes for the program, from another CPU: only home can do that */
    const size_t shared_paid = g_account->used;
    assert(mm_user_range_validate_current(AT(0), 1U, BH_USER_ACCESS_WRITE) == K_OK && g_went_home);
    assert(used_pages() == before + 1U && g_account->used <= shared_paid);
    assert(entry_at(AT(0))->physical != of_copy(0U)->physical && is_writable(entry_at(AT(0))));
    memset((void *)entry_at(AT(0))->physical, 0xB1, PAGE_SIZE);
    assert(byte_at(of_copy(0U)) == 0xA1U && !is_writable(of_copy(0U)));

    /* The other one is alone with the old page now, so it keeps that */
    assert(write_fault(copy, 0U) == K_OK && is_writable(of_copy(0U)));
    assert(used_pages() == before + 1U && byte_at(of_copy(0U)) == 0xA1U);
    /* Again, from a CPU that remembers the lesser right */
    flushes = g_flushes;
    assert(write_fault(copy, 0U) == K_OK && g_flushes == flushes + 1U);

    /* A page that was missing is new for each */
    #ifdef BHARAT_ENABLE_DEMAND_PAGING
    assert(write_fault(copy, 2U) == K_OK && entry_at(AT(2))->physical == 0U);
#else
    assert(write_fault(g_space, 2U) == K_OK && !is_writable(of_copy(2U)));
#endif

    drop_copy(copy);
    assert(used_pages() == before && write_fault(g_space, 1U) == K_OK &&
           used_pages() == before && byte_at(entry_at(AT(1))) == 0xA2U);
    assert(g_account->used == paid);

    /* The copy lives longer than the original's use of the memory */
    copy = share();
    assert(vm_unmap_region(g_space, AT(0), 3U * PAGE_SIZE) == K_OK && used_pages() == before);
    assert(byte_at(of_copy(0U)) == 0xB1U && write_fault(copy, 0U) == K_OK);
    drop_copy(copy);
    assert(used_pages() == 0U);
    g_has_contents = false;
    end();
}

/* mprotect() and munmap() for parts of what is shared */
static void test_shared_parts(void) {
    begin_with_pages();
    address_space_t *copy = share();
    /* mprotect() must not give the right to write to a shared page */
    assert(vm_protect_region(g_space, AT(0), 2U * PAGE_SIZE, RW & ~VM_PROT_WRITE) == K_OK);
    assert(write_fault(g_space, 0U) == K_ERR_DENIED);
    assert(vm_protect_region(g_space, AT(0), 2U * PAGE_SIZE, RW) == K_OK);
    assert(!is_writable(entry_at(AT(0))) && !is_writable(entry_at(AT(1))));
    assert(write_fault(g_space, 1U) == K_OK && is_writable(entry_at(AT(1))) &&
           byte_at(entry_at(AT(1))) == 0xA2U && !is_writable(entry_at(AT(0))));
    drop_copy(copy);

    /* A part goes while the rest stays shared */
    copy = share();
    assert(vm_unmap_region(g_space, AT(1), PAGE_SIZE) == K_OK);
    assert(entry_at(AT(1))->physical == 0U && byte_at(of_copy(1U)) == 0xA2U);
    assert(entry_at(AT(0))->physical == of_copy(0U)->physical);
    assert(write_fault(g_space, 0U) == K_OK && write_fault(copy, 1U) == K_OK);
    drop_copy(copy);

    /* The copy gives back the first page and keeps nothing of it */
    copy = share();
    assert(vm_unmap_region(copy, AT(0), PAGE_SIZE) == K_OK && of_copy(0U)->physical == 0U);
    assert(write_fault(g_space, 0U) == K_OK && write_fault(g_space, 2U) == K_OK &&
           tables_of(g_space) == 0U);
    drop_copy(copy);
    g_has_contents = false;
    end();
}

/* The same for pages that two programs share. In the pauses the other threads take the pages that
 * they write to out of the table, which also changes the order of the tables. */
static void others_write(void) {
    assert(demand_region_fill(g_space, aspace_lookup_region(g_space, AT(g_other_page)),
                              AT(g_other_page), VM_PROT_WRITE) == K_OK);
}
static void test_large_changes_of_shared_pages_pause(void) {
    g_many = 36U;
    begin();
    (void)reserve(0U, g_many);
    g_other_page = PAGES;
    (void)reserve(g_other_page, 1U);
    g_has_contents = true;
    assert(fill_many() == K_OK && write_fault(g_space, g_other_page) == K_OK);
    address_space_t *copy = share();
    assert(pauses_of(others_write, protect_many) == 1U);
    assert(!is_writable(entry_at(AT(0))) && is_writable(entry_at(AT(g_other_page))));
    drop_copy(copy);

    copy = share();
    assert(pauses_of(others_write, unmap_many) == 2U); /* out of the tables, and then freed */
    for (uint32_t i = 0U; i < g_many; ++i)
        assert(entry_at(AT(i))->physical == 0U && of_copy(i)->physical != 0U);
    assert(aspace_lookup_region(g_space, AT(0)) == NULL && tables_of(g_space) == 0U);
    drop_copy(copy);
    assert(used_pages() == 1U);
    g_has_contents = false;
    end();
}

static void test_sharing_fails(void) {
    begin_with_pages();
    const uint32_t before = used_pages();
    bool copied = false;
    address_space_t *copy;
    for (size_t more = 0U; !copied; more += 64U) {
        copy = new_copy();
        g_account->limit = g_account->used + more;
        copied = demand_copy_memory(copy, g_space, DEMAND_COPY_ON_WRITE) == K_OK;
        g_account->limit = 1U << 20;
        drop_copy(copy);
        assert(used_pages() == before);
        /* The original goes on, whatever was shared already */
        assert(write_fault(g_space, 0U) == K_OK && write_fault(g_space, 1U) == K_OK);
        assert(is_writable(entry_at(AT(0))) && byte_at(entry_at(AT(1))) == 0xA2U);
        assert(used_pages() == before);
    }

    /* A CPU that does not answer may still write, so there is no copy. The next attempt asks it
     * again, although nothing changes in the tables any more. */
    copy = new_copy();
    g_flush_fails = true;
    assert(demand_copy_memory(copy, g_space, DEMAND_COPY_ON_WRITE) == K_ERR_TIMEOUT);
    g_flush_fails = false;
    forget_stale();
    drop_copy(copy);
    uint32_t flushes = g_flushes;
    copy = share();
    assert(g_flushes == flushes + 1U);
    flushes = g_flushes;
    drop_copy(copy);
    copy = share(); /* nobody could write since */
    assert(g_flushes == flushes);

    /* A write that cannot be done leaves the shared page as it was */
    g_flush_fails = true;
    assert(write_fault(g_space, 0U) == K_ERR_TIMEOUT);
    g_flush_fails = false;
    forget_stale();
    assert(entry_at(AT(0))->physical == of_copy(0U)->physical && !is_writable(entry_at(AT(0))));
    phys_addr_t others[PAGES];
    uint32_t count = 0U;
    while ((others[count] = mm_alloc_page_policy_at(NULL, 0U)) != 0U) ++count;
    assert(write_fault(g_space, 0U) == K_ERR_NO_MEMORY);
    assert(entry_at(AT(0))->physical == of_copy(0U)->physical && byte_at(of_copy(0U)) == 0xA1U);
    while (count > 0U) mm_free_page(others[--count]);
    assert(write_fault(g_space, 0U) == K_OK);
    drop_copy(copy);
    assert(used_pages() == before);

    /* A copy of everything at once also has its own of what is shared already */
    copy = share();
    drop_copy(copy);
    copy = new_copy();
    assert(demand_copy_memory(copy, g_space, DEMAND_COPY_NOW) == K_OK);
    assert(used_pages() == 2U * before && is_writable(of_copy(1U)) && byte_at(of_copy(1U)) == 0xA2U);
    drop_copy(copy);
    g_has_contents = false;
    end();
}

int main(void) {
    test_reserve_is_checked();
    test_free_range();
    test_kernel_ranges();
    test_close_frees_after_the_flush();
    test_linux_style_parts();
    test_pages_go_together();
    test_removal_pauses();
    test_large_changes_pause();
    test_copy();
    test_parts_left_out();
    test_shared_until_written();
    test_shared_parts();
    test_large_changes_of_shared_pages_pause();
    test_sharing_fails();
#ifdef BHARAT_ENABLE_DEMAND_PAGING
    test_pages_come_with_the_touch();
    test_no_memory();
    test_kernel_touches_first();
    test_kernel_mapping_is_no_page();
#else
    test_all_pages_come_at_once();
#endif
    printf("test_demand_region passed\n");
    return 0;
}
