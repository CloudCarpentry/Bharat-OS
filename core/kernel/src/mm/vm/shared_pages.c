#include "shared_pages.h"

#if defined(BHARAT_COPY_ON_WRITE)

#include "atomic.h"
#include "hal/hal.h"
#include "lib/base/string.h"
#include "mm.h"
#include "mm/mem_account.h"
#include "mm/numa_policy.h"
#include "mm/physmap.h"
#include "mm/prot_domain.h"
#include "mm/tlb.h"
#include "mm/vm_mapping.h"
#include "sched/sched.h"

/* So that a table is one page. It covers about 2 MiB, or 4 on a 32-bit CPU. */
#define TABLE_PAGES ((PAGE_SIZE - 32U) / sizeof(uintptr_t))
#define TABLE_BYTES ((uintptr_t)TABLE_PAGES * PAGE_SIZE)

/* In an entry, once the page tables do not hold the page any more */
#define PAGE_UNMAPPED 1U

/* The pages from first on: their physical addresses, or 0 */
typedef struct {
    list_head_t link; /* in address_space_t.shared; the one that was used last comes first */
    uintptr_t first;
    uint32_t used;
    uintptr_t pages[TABLE_PAGES];
} page_table_t;

_Static_assert(sizeof(page_table_t) <= PAGE_SIZE, "one page");

static page_table_t *table_of(list_head_t *node) { return list_entry(node, page_table_t, link); }

/* What the page tables may allow as long as others hold the page */
static uint32_t shared_prot(const vm_region_t *region) {
    return region->prot & ~(uint32_t)VM_PROT_WRITE;
}

static phys_addr_t page_allocate(uintptr_t address) {
    bh_thread_t *current = sched_current_thread();
    return mm_alloc_page_policy_at(current ? &current->numa_affinity : NULL, address);
}

static page_table_t *table_find(address_space_t *aspace, uintptr_t address) {
    const uintptr_t first = address - address % TABLE_BYTES;
    for (list_head_t *node = aspace->shared.next; node != &aspace->shared; node = node->next) {
        page_table_t *table = table_of(node);
        if (table->first != first) continue;
        if (aspace->shared.next != node) { /* the next page is most likely in it too */
            list_del(node);
            list_add(node, &aspace->shared);
        }
        return table;
    }
    return NULL;
}

static uintptr_t *entry_in(page_table_t *table, uintptr_t address) {
    return &table->pages[(address - table->first) / PAGE_SIZE];
}

static kstatus_t table_get(address_space_t *aspace, uintptr_t address, page_table_t **out) {
    *out = table_find(aspace, address);
    if (*out) return K_OK;
    const kstatus_t status = mem_account_charge(aspace->account, PAGE_SIZE);
    if (status != K_OK) return status;
    const phys_addr_t physical = page_allocate(address);
    page_table_t *table = physical != 0U ? physmap_phys_to_virt(physical) : NULL;
    if (!table) {
        if (physical != 0U) mm_free_page(physical);
        mem_account_uncharge(aspace->account, PAGE_SIZE);
        return K_ERR_NO_MEMORY;
    }
    memset(table, 0, sizeof(*table));
    table->first = address - address % TABLE_BYTES;
    list_add(&table->link, &aspace->shared);
    *out = table;
    return K_OK;
}

static void table_free_if_empty(address_space_t *aspace, page_table_t *table) {
    if (table->used != 0U) return;
    list_del(&table->link);
    mm_free_page(physmap_virt_to_phys(table));
    mem_account_uncharge(aspace->account, PAGE_SIZE);
}

/* The entries of a table that belong to the region: from *first up to the result */
static uint32_t entries_of(const page_table_t *table, const vm_region_t *region, uint32_t *first) {
    const uintptr_t region_last = region->base + (region->length - 1U);
    if (region_last < table->first || region->base > table->first + (TABLE_BYTES - 1U)) {
        *first = 0U;
        return 0U;
    }
    *first = region->base > table->first ? (uint32_t)((region->base - table->first) / PAGE_SIZE) : 0U;
    return region_last - table->first < TABLE_BYTES
               ? (uint32_t)((region_last - table->first) / PAGE_SIZE) + 1U : TABLE_PAGES;
}

/* So many pages are done without a pause, see aspace_begin_change(). More than of a region's own pages,
 * because nothing is cleared, and seldom is one freed. */
#define PAGES_AT_ONCE 32U

/* Meanwhile other threads may change the list and the other entries, but the table stays */
static void pause_after(page_table_t *table, uint32_t *pages) {
    if (++*pages % PAGES_AT_ONCE != 0U) return;
    ++table->used;
    sched_pause_long_work();
    --table->used;
}

/* The table with this address or the first one after it, or NULL. Changes no order. */
static page_table_t *table_from(const address_space_t *aspace, uintptr_t address) {
    page_table_t *best = NULL;
    for (list_head_t *node = aspace->shared.next; node != &aspace->shared; node = node->next) {
        page_table_t *table = table_of(node);
        if (table->first + (TABLE_BYTES - 1U) >= address && (!best || table->first < best->first))
            best = table;
    }
    return best;
}

/* The next table that the region has a part of, or NULL. *from begins with the base of the region.
 * In the order of the addresses, because the order of the list may change in a pause. */
static page_table_t *table_next(const address_space_t *aspace, const vm_region_t *region,
                                uintptr_t *from) {
    const uintptr_t last = region->base + (region->length - 1U);
    if (*from < region->base || *from > last) return NULL;
    page_table_t *table = table_from(aspace, *from);
    if (!table || table->first > last) return NULL;
    *from = table->first + TABLE_BYTES; /* before the region if that was the end of all addresses */
    return table;
}

bool shared_pages_are_in(const address_space_t *aspace, const vm_region_t *region) {
    for (list_head_t *node = aspace->shared.next; node != &aspace->shared; node = node->next) {
        uint32_t i;
        const uint32_t end = entries_of(table_of(node), region, &i);
        for (; i < end; ++i) if (table_of(node)->pages[i] != 0U) return true;
    }
    return false;
}

kstatus_t shared_pages_visit(address_space_t *aspace, const vm_region_t *region,
                             shared_page_visit_t visit, void *context) {
    uintptr_t from = region->base;
    uint32_t done = 0U;
    for (page_table_t *table; (table = table_next(aspace, region, &from)) != NULL;) {
        uint32_t i;
        const uint32_t end = entries_of(table, region, &i);
        for (; i < end; ++i) {
            const uintptr_t entry = table->pages[i];
            if (entry == 0U || (entry & PAGE_UNMAPPED) != 0U) continue;
            const kstatus_t status = visit(context, table->first + i * PAGE_SIZE, (phys_addr_t)entry);
            if (status != K_OK) return status;
            pause_after(table, &done);
        }
        table_free_if_empty(aspace, table); /* others may have taken the last page in a pause */
    }
    return K_OK;
}

kstatus_t shared_pages_take(address_space_t *aspace, vm_region_t *region) {
    list_head_t *node = region->pages.next;
    while (node != &region->pages) {
        page_t *page = list_entry(node, page_t, list);
        const uintptr_t address = (uintptr_t)page->object_id;
        node = node->next;
        if ((address & PAGE_UNMAPPED) != 0U) continue; /* on its way out */
        page_table_t *table;
        kstatus_t status = table_get(aspace, address, &table);
        if (status != K_OK) return status;
        if ((region->prot & VM_PROT_WRITE) != 0U) {
            region->region_flags |= VM_REGION_FLAG_WAS_WRITABLE;
            status = (kstatus_t)prot_domain_protect_region(aspace->prot_domain, address, PAGE_SIZE,
                                                           shared_prot(region));
        }
        if (status != K_OK) {
            table_free_if_empty(aspace, table);
            return status;
        }
        *entry_in(table, address) = (uintptr_t)page_to_phys(page);
        ++table->used;
        list_del(&page->list);
        page->object_id = 0U;
    }
    return K_OK;
}

typedef struct {
    address_space_t *aspace;
    uint32_t prot;
} holder_t;

static kstatus_t page_hold(void *context, uintptr_t address, phys_addr_t physical) {
    const holder_t *to = context;
    page_table_t *table;
    kstatus_t status = table_get(to->aspace, address, &table);
    if (status != K_OK) return status;
    page_t *page = phys_to_page(physical);
    status = mem_account_charge(to->aspace->account, PAGE_SIZE);
    if (status == K_OK && (!page || bh_refcount_try_inc(&page->ref_count) != K_OK)) {
        mem_account_uncharge(to->aspace->account, PAGE_SIZE);
        status = K_ERR_NO_RESOURCES;
    }
    if (status != K_OK) {
        table_free_if_empty(to->aspace, table);
        return status;
    }
    *entry_in(table, address) = (uintptr_t)physical;
    ++table->used;
    return (kstatus_t)prot_domain_map_region(to->aspace->prot_domain, address, (uintptr_t)physical,
                                             PAGE_SIZE, to->prot);
}

kstatus_t shared_pages_copy(address_space_t *to, address_space_t *from,
                            const vm_region_t *region) {
    holder_t holder = {to, shared_prot(region)};
    return shared_pages_visit(from, region, page_hold, &holder);
}

static kstatus_t map_own(address_space_t *aspace, const vm_region_t *region, uintptr_t address,
                         phys_addr_t physical) {
    return (kstatus_t)prot_domain_map_region(aspace->prot_domain, address, (uintptr_t)physical,
                                             PAGE_SIZE, region->prot);
}

/* A new page in the place of the shared one. In between there is none, so that no CPU still reads
 * the old page after another one has written to the new one. */
static kstatus_t replace(address_space_t *aspace, const vm_region_t *region, uintptr_t address,
                         phys_addr_t shared, phys_addr_t *out) {
    const phys_addr_t physical = page_allocate(address);
    if (physical == 0U) return K_ERR_NO_MEMORY;
    const void *from = physmap_phys_to_virt(shared);
    void *to = physmap_phys_to_virt(physical);
    kstatus_t status = K_ERR_NO_MEMORY;
    if (from && to) {
        memcpy(to, from, PAGE_SIZE);
        smp_wmb(); /* another CPU that finds the page finds what is in it */
        status = (kstatus_t)prot_domain_unmap_region(aspace->prot_domain, address, PAGE_SIZE);
    }
    if (status == K_OK) {
        status = tlb_invalidate_changed(aspace, address, PAGE_SIZE, TLB_INV_PAGE) == 0
                     ? map_own(aspace, region, address, physical) : K_ERR_TIMEOUT;
        /* What was there before needs no memory for tables, and what a CPU remembers is right */
        if (status != K_OK)
            (void)prot_domain_map_region(aspace->prot_domain, address, (uintptr_t)shared, PAGE_SIZE,
                                         shared_prot(region));
    }
    if (status != K_OK) {
        mm_free_page(physical);
        return status;
    }
    *out = physical;
    return K_OK;
}

kstatus_t shared_page_own(address_space_t *aspace, vm_region_t *region, uintptr_t address,
                          bool *was_shared) {
    page_table_t *table = table_find(aspace, address);
    uintptr_t *entry = table ? entry_in(table, address) : NULL;
    *was_shared = entry && *entry != 0U;
    if (!*was_shared) return K_OK;
    if ((*entry & PAGE_UNMAPPED) != 0U) return K_ERR_VM_UNMAPPED;

    const phys_addr_t shared = (phys_addr_t)*entry;
    phys_addr_t own = shared;
    kstatus_t status;
    if (bh_refcount_read(&phys_to_page(shared)->ref_count) == 1U) {
        /* All others have gone. A CPU that remembers the lesser right asks again. */
        status = (kstatus_t)prot_domain_protect_region(aspace->prot_domain, address, PAGE_SIZE,
                                                       region->prot);
        if (status == K_OK)
            (void)tlb_invalidate_changed(aspace, address, PAGE_SIZE, TLB_INV_PAGE);
    } else {
        status = replace(aspace, region, address, shared, &own);
        if (status == K_OK) mm_free_page(shared); /* gives back what this region held */
    }
    if (status != K_OK) return status;
    *entry = 0U;
    --table->used;
    table_free_if_empty(aspace, table);
    page_t *page = phys_to_page(own);
    page->object_id = address;
    list_add_tail(&page->list, &region->pages);
    return K_OK;
}

typedef struct {
    address_space_t *aspace;
    uint32_t prot;
    bool becomes_code;
} protect_t;

static kstatus_t page_protect(void *context, uintptr_t address, phys_addr_t physical) {
    const protect_t *protect = context;
    const void *code = protect->becomes_code ? physmap_phys_to_virt(physical) : NULL;
    if (code) hal_cpu_write_back_code(code, PAGE_SIZE);
    return (kstatus_t)prot_domain_protect_region(protect->aspace->prot_domain, address, PAGE_SIZE,
                                                 protect->prot);
}

kstatus_t shared_pages_protect(address_space_t *aspace, const vm_region_t *region,
                               bool becomes_code) {
    protect_t protect = {aspace, shared_prot(region), becomes_code};
    return shared_pages_visit(aspace, region, page_protect, &protect);
}

kstatus_t shared_pages_unmap(address_space_t *aspace, const vm_region_t *region) {
    uintptr_t from = region->base;
    uint32_t done = 0U;
    for (page_table_t *table; (table = table_next(aspace, region, &from)) != NULL;) {
        uint32_t i;
        const uint32_t end = entries_of(table, region, &i);
        for (; i < end; ++i) {
            if (table->pages[i] == 0U || (table->pages[i] & PAGE_UNMAPPED) != 0U) continue;
            const kstatus_t status = (kstatus_t)prot_domain_unmap_region(
                aspace->prot_domain, table->first + i * PAGE_SIZE, PAGE_SIZE);
            if (status != K_OK) return status;
            table->pages[i] |= PAGE_UNMAPPED;
            pause_after(table, &done);
        }
    }
    return K_OK;
}

void shared_pages_free(address_space_t *aspace, const vm_region_t *region) {
    uintptr_t from = region->base;
    uint32_t done = 0U;
    for (page_table_t *table; (table = table_next(aspace, region, &from)) != NULL;) {
        uint32_t i;
        const uint32_t end = entries_of(table, region, &i);
        for (; i < end; ++i) {
            const uintptr_t entry = table->pages[i];
            if (entry == 0U) continue;
            table->pages[i] = 0U;
            --table->used;
            mm_free_page((phys_addr_t)(entry & ~(uintptr_t)PAGE_UNMAPPED)); /* if it is the last */
            mem_account_uncharge(aspace->account, PAGE_SIZE);
            pause_after(table, &done);
        }
        table_free_if_empty(aspace, table);
    }
}

#endif /* BHARAT_COPY_ON_WRITE */
