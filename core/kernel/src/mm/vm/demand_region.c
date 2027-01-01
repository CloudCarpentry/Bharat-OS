#include "mm/demand_region.h"

#include "bharat_config.h"
#include "atomic.h"
#include "hal/hal.h"
#include "kernel.h"
#include "lib/base/string.h"
#include "mm.h"
#include "mm/mem_account.h"
#include "mm/numa_policy.h"
#include "mm/physmap.h"
#include "mm/prot_domain.h"
#include "mm/tlb.h"
#include "mm/vm_mapping.h"
#include "sched/sched.h"
#include "shared_pages.h"

/* page_t.object_id of these pages: the address in the program, and this bit once the page
 * tables do not hold the page any more */
#define PAGE_UNMAPPED 1U

/* Above this many pages one flush of the whole address space is cheaper */
#define FLUSH_PAGES_MAX 64U

#define WX (VM_PROT_WRITE | VM_PROT_EXEC)

static page_t *page_of(list_head_t *node) {
    return list_entry(node, page_t, list);
}

/* So many pages are done without a pause, see aspace_begin_change() */
#define PAGES_AT_ONCE 8U
/* Pages that follow each other lose their mapping with one flush, which takes as long as several
 * pages, so more of them are done */
#define UNMAP_AT_ONCE 64U

static void pause_after(uint32_t *pages) {
#if defined(BHARAT_PROFILE_MPU_ONLY)
    (void)pages; /* there are none */
#else
    if (++*pages % PAGES_AT_ONCE == 0U) sched_pause_long_work();
#endif
}

typedef enum { NOT_MAPPED, MAPPED_FOR_KERNEL, MAPPED_FOR_PROGRAM } mapping_t;

static mapping_t mapping_at(const address_space_t *aspace, uintptr_t page) {
    uintptr_t physical = 0U;
    uint32_t prot = 0U;
    if (prot_domain_query_region(aspace->prot_domain, page, &physical, &prot) != K_OK)
        return NOT_MAPPED;
    return (prot & VM_PROT_USER) != 0U ? MAPPED_FOR_PROGRAM : MAPPED_FOR_KERNEL;
}

bool demand_page_is_present(const address_space_t *aspace, uintptr_t page) {
    return mapping_at(aspace, page) == MAPPED_FOR_PROGRAM;
}

bool demand_page_is_writable(const address_space_t *aspace, uintptr_t page) {
    uintptr_t physical = 0U;
    uint32_t prot = 0U;
    const uint32_t needed = VM_PROT_USER | VM_PROT_WRITE;
    return prot_domain_query_region(aspace->prot_domain, page, &physical, &prot) == K_OK &&
           (prot & needed) == needed;
}

static bool has_pages(const address_space_t *aspace, const vm_region_t *region) {
    return !list_empty(&region->pages) || shared_pages_are_in(aspace, region);
}

static bool region_flush(address_space_t *aspace, const vm_region_t *region) {
    const tlb_inv_kind_t kind =
        region->length > FLUSH_PAGES_MAX * PAGE_SIZE ? TLB_INV_ASPACE : TLB_INV_RANGE;
    return tlb_invalidate_changed(aspace, region->base, region->length, kind) == 0;
}

/* from: what the page contains, for a space that no CPU has used yet, or NULL for zeros */
static kstatus_t page_add(address_space_t *aspace, vm_region_t *region, uintptr_t address,
                          const void *from) {
    kstatus_t status = mem_account_charge(aspace->account, PAGE_SIZE);
    if (status != K_OK) return status;

    bh_thread_t *current = sched_current_thread();
    const phys_addr_t physical =
        mm_alloc_page_policy_at(current ? &current->numa_affinity : NULL, address);
    if (physical == 0U) {
        mem_account_uncharge(aspace->account, PAGE_SIZE);
        return K_ERR_NO_MEMORY;
    }
    const bool replaces = mapping_at(aspace, address) == MAPPED_FOR_KERNEL;
    page_t *page = phys_to_page(physical);
    void *contents = physmap_phys_to_virt(physical);
    status = K_ERR_NO_MEMORY;
    if (page && contents) {
        if (from) memcpy(contents, from, PAGE_SIZE);
        else memset(contents, 0, PAGE_SIZE);
        if (from && (region->prot & VM_PROT_EXEC) != 0U) hal_cpu_write_back_code(contents, PAGE_SIZE);
        smp_wmb(); /* another CPU that finds the page finds what is in it */
        status = (kstatus_t)prot_domain_map_region(aspace->prot_domain, address, physical,
                                                   PAGE_SIZE, region->prot);
    }
    if (status != K_OK) {
        mm_free_page(physical);
        mem_account_uncharge(aspace->account, PAGE_SIZE);
        return status;
    }
    page->object_id = address;
    list_add_tail(&page->list, &region->pages);
    /* A CPU that remembers the kernel's mapping would write to other memory */
    if (replaces && !from &&
        tlb_invalidate_changed(aspace, address, PAGE_SIZE, TLB_INV_PAGE) != 0) {
        if (prot_domain_unmap_region(aspace->prot_domain, address, PAGE_SIZE) == K_OK)
            page->object_id |= PAGE_UNMAPPED;
        return K_ERR_TIMEOUT;
    }
    return K_OK;
}

static kstatus_t access_check(const vm_region_t *region, uint32_t access) {
    if ((region->region_flags & VM_REGION_FLAG_CLOSING) != 0U) return K_ERR_VM_UNMAPPED;
    return (region->prot & access) == access ? K_OK : K_ERR_DENIED;
}

kstatus_t demand_region_fill(address_space_t *aspace, vm_region_t *region, uintptr_t address,
                             uint32_t access) {
    kstatus_t status = access_check(region, access);
    if (status != K_OK) return status;
    const uintptr_t page = address & ~(uintptr_t)(PAGE_SIZE - 1U);
    if (!demand_page_is_present(aspace, page)) return page_add(aspace, region, page, NULL);
    if ((access & VM_PROT_WRITE) != 0U && shared_pages_exist(aspace)) {
        bool was_shared = false;
        status = shared_page_own(aspace, region, page, &was_shared);
        if (was_shared) return status;
    }
    /* A CPU may remember that there was no page. If the flush fails, it asks again. */
    (void)tlb_invalidate_all(aspace, page, PAGE_SIZE, TLB_INV_PAGE);
    return K_OK;
}

kstatus_t demand_region_fill_range(address_space_t *aspace, vm_region_t *region,
                                   uintptr_t first, uintptr_t last, uint32_t access) {
    kstatus_t status = access_check(region, access);
    const uintptr_t last_page = last & ~(uintptr_t)(PAGE_SIZE - 1U);
    const bool may_share = (access & VM_PROT_WRITE) != 0U && shared_pages_exist(aspace);
    bool was_shared;
    uint32_t done = 0U;
    for (uintptr_t page = first & ~(uintptr_t)(PAGE_SIZE - 1U); status == K_OK;
         page += PAGE_SIZE) {
        if (!demand_page_is_present(aspace, page)) status = page_add(aspace, region, page, NULL);
        else if (may_share) status = shared_page_own(aspace, region, page, &was_shared);
        if (page == last_page) break;
        /* Who only looks at its memory during other long work could lose the region in a pause */
        if (aspace->changer) pause_after(&done);
    }
    return status;
}

/* The pages of a new region, in a build where no access may wait for one */
static kstatus_t fill_unless_on_demand(address_space_t *aspace, vm_region_t *region) {
#ifdef BHARAT_ENABLE_DEMAND_PAGING
    (void)aspace; (void)region;
    return K_OK;
#else
    return demand_region_fill_range(aspace, region, region->base,
                                    region->base + (region->length - 1U), 0U);
#endif
}

kstatus_t demand_region_reserve(address_space_t *aspace, uintptr_t base, size_t length,
                                uint32_t prot, uint32_t map_flags, vm_inherit_t inherit,
                                vm_region_t **out_region) {
    if (!aspace || !aspace->prot_domain) return K_ERR_BAD_STATE;
    if (aspace->prot_domain->mode != PROT_MODE_MMU_FULL &&
        aspace->prot_domain->mode != PROT_MODE_MMU_LITE) return K_ERR_UNSUPPORTED;
    if ((prot & WX) == WX) return K_ERR_VM_PROT;
    if (length == 0U || length > (uintptr_t)-1 - base || base < aspace->user_base ||
        (aspace->user_limit != 0U && base + (length - 1U) > aspace->user_limit)) {
        return K_ERR_INVALID_ARG;
    }

    vm_region_t *region = NULL;
    kstatus_t status = (kstatus_t)aspace_region_reserve(aspace, base, length, prot, map_flags,
                                                        inherit, &region);
    if (status != K_OK) return status;
    region->region_flags |= VM_REGION_FLAG_DEMAND;
    status = fill_unless_on_demand(aspace, region);
    if (status != K_OK) {
        /* If a CPU does not answer, the pages stay with the region until the program ends */
        if (demand_region_close(aspace, region) == K_OK)
            (void)aspace_region_detach(aspace, base);
        return status;
    }
    if (out_region) *out_region = region;
    return K_OK;
}

/* What the loader of programs made has all its pages, but no list of them. With one, it is a
 * region like the others. */
static kstatus_t list_loaded_pages(const address_space_t *aspace, vm_region_t *region) {
    uintptr_t physical = 0U;
    uint32_t prot = 0U;
    for (size_t done = 0U; done < region->length; done += PAGE_SIZE)
        /* Without access for the program, the page cannot be told from a mapping of the kernel */
        if (prot_domain_query_region(aspace->prot_domain, region->base + done, &physical,
                                     &prot) != K_OK || (prot & VM_PROT_USER) == 0U ||
            !phys_to_page((phys_addr_t)physical))
            return K_ERR_UNSUPPORTED;
    for (size_t done = 0U; done < region->length; done += PAGE_SIZE) {
        (void)prot_domain_query_region(aspace->prot_domain, region->base + done, &physical, &prot);
        page_t *page = phys_to_page((phys_addr_t)physical);
        page->object_id = region->base + done;
        list_add_tail(&page->list, &region->pages);
    }
    region->region_flags &= ~(uint32_t)VM_REGION_FLAG_OWNS_PAGES;
    region->region_flags |= VM_REGION_FLAG_DEMAND;
    return K_OK;
}

typedef struct {
    address_space_t *aspace;
    vm_region_t *region;
} place_t;

static kstatus_t page_copy(void *context, uintptr_t address, phys_addr_t physical) {
    const place_t *to = context;
    const void *contents = physmap_phys_to_virt(physical);
    return contents ? page_add(to->aspace, to->region, address, contents) : K_ERR_VM_UNMAPPED;
}

static kstatus_t copy_now(address_space_t *to, vm_region_t *copy, address_space_t *from,
                          const vm_region_t *region) {
    place_t place = {to, copy};
    kstatus_t status = shared_pages_visit(from, region, page_copy, &place);
    for (list_head_t *node = region->pages.next; status == K_OK && node != &region->pages;
         node = node->next) {
        page_t *page = page_of(node);
        const uintptr_t address = (uintptr_t)page->object_id;
        if ((address & PAGE_UNMAPPED) == 0U) status = page_copy(&place, address, page_to_phys(page));
    }
    return status;
}

static kstatus_t region_copy(address_space_t *to, address_space_t *from, vm_region_t *region,
                             demand_copy_t how) {
    if ((region->region_flags & VM_REGION_FLAG_NOT_COPIED) != 0U) return K_OK;
    /* Memory that belongs to a capability. The copy of a program gets no capability. */
    if (region->object ||
        (region->region_flags & (VM_REGION_FLAG_DEMAND | VM_REGION_FLAG_OWNS_PAGES)) == 0U)
        return K_ERR_UNSUPPORTED;
    const bool empty = (region->region_flags & VM_REGION_FLAG_COPIED_EMPTY) != 0U;
    kstatus_t status = K_OK;
    if ((region->region_flags & VM_REGION_FLAG_DEMAND) == 0U && !empty)
        status = list_loaded_pages(from, region);
    if (status != K_OK) return status;
    vm_region_t *copy = NULL;
    status = (kstatus_t)aspace_region_reserve(to, region->base, region->length, region->prot,
                                              region->map_flags, region->inherit, &copy);
    if (status != K_OK) return status;
    copy->region_flags |= VM_REGION_FLAG_DEMAND |
                          (region->region_flags & (VM_REGION_FLAG_STACK | VM_REGION_FLAG_READ_ONLY |
                                                   VM_REGION_FLAG_COPIED_EMPTY));
    if (empty) return fill_unless_on_demand(to, copy);
    if (how == DEMAND_COPY_NOW) return copy_now(to, copy, from, region);
    status = shared_pages_take(from, region);
    return status == K_OK ? shared_pages_copy(to, from, region) : status;
}

/* After this no CPU writes to a shared page any more. What was left from an earlier copy that
 * failed counts too. */
static kstatus_t end_writing(address_space_t *aspace) {
    bool was_writable = false;
    for (const vm_region_t *region = aspace->regions; region; region = region->next)
        was_writable |= (region->region_flags & VM_REGION_FLAG_WAS_WRITABLE) != 0U;
    if (!was_writable) return K_OK;
    if (tlb_invalidate_changed(aspace, 0U, 0U, TLB_INV_ASPACE) != 0) return K_ERR_TIMEOUT;
    for (vm_region_t *region = aspace->regions; region; region = region->next)
        region->region_flags &= ~(uint32_t)VM_REGION_FLAG_WAS_WRITABLE;
    return K_OK;
}

bool demand_can_copy(const address_space_t *aspace, demand_copy_t how) {
    /* Without translation, two programs cannot use one address */
    return aspace && aspace->prot_domain &&
           (aspace->prot_domain->mode == PROT_MODE_MMU_FULL ||
            aspace->prot_domain->mode == PROT_MODE_MMU_LITE) &&
           (how == DEMAND_COPY_NOW || SHARED_PAGES_EXIST);
}

kstatus_t demand_copy_memory(address_space_t *to, address_space_t *from, demand_copy_t how) {
    if (!to || !from || !to->prot_domain || !from->prot_domain) return K_ERR_BAD_STATE;
    if (!demand_can_copy(to, DEMAND_COPY_NOW)) return K_ERR_UNSUPPORTED;
    /* The CPU that owns both changes who holds a page */
    if (!SHARED_PAGES_EXIST || to->owner_core_id != from->owner_core_id) how = DEMAND_COPY_NOW;
    bool has_new_code = false;
    for (vm_region_t *region = from->regions; region; region = region->next) {
        if ((region->region_flags & VM_REGION_FLAG_CLOSING) != 0U) continue;
        const kstatus_t status = region_copy(to, from, region, how);
        if (status != K_OK) return status;
        has_new_code |= how == DEMAND_COPY_NOW && (region->prot & VM_PROT_EXEC) != 0U;
    }
    if (has_new_code) hal_cpu_publish_code(false);
    return end_writing(from);
}

kstatus_t demand_region_protect(address_space_t *aspace, vm_region_t *region, uint32_t prot) {
    if ((prot & WX) == WX) return K_ERR_VM_PROT;
    kstatus_t status = access_check(region, 0U);
    if (status != K_OK) return status;
    const bool becomes_code = (prot & VM_PROT_EXEC) != 0U && (region->prot & VM_PROT_EXEC) == 0U;
    region->prot = prot;
    if (!has_pages(aspace, region)) return K_OK;
    uint32_t done = 0U;
    for (list_head_t *node = region->pages.next; node != &region->pages; node = node->next) {
        const uintptr_t address = (uintptr_t)page_of(node)->object_id;
        if ((address & PAGE_UNMAPPED) != 0U) continue;
        if (becomes_code) {
            const void *code = physmap_phys_to_virt(page_to_phys(page_of(node)));
            if (code) hal_cpu_write_back_code(code, PAGE_SIZE);
        }
        status = (kstatus_t)prot_domain_protect_region(aspace->prot_domain, address, PAGE_SIZE,
                                                       prot);
        if (status != K_OK) return status;
        pause_after(&done);
    }
    status = shared_pages_protect(aspace, region, becomes_code);
    if (status != K_OK) return status;
    if (becomes_code) hal_cpu_publish_code(true);
    /* A right that was taken away must not live on in a TLB */
    return region_flush(aspace, region) ? K_OK : K_ERR_TIMEOUT;
}

void demand_region_free_pages(address_space_t *aspace, vm_region_t *region) {
    uint32_t done = 0U;
    while (!list_empty(&region->pages)) {
        page_t *page = page_of(region->pages.next);
        list_del(&page->list);
        page->object_id = 0U;
        mm_free_page(page_to_phys(page));
        mem_account_uncharge(aspace->account, PAGE_SIZE);
        pause_after(&done);
    }
    shared_pages_free(aspace, region);
}

kstatus_t demand_region_close(address_space_t *aspace, vm_region_t *region) {
    region->region_flags |= VM_REGION_FLAG_CLOSING;
    if (!has_pages(aspace, region)) return K_OK;
    size_t done = 0U;
    for (list_head_t *node = region->pages.next; node != &region->pages;) {
        page_t *page = page_of(node);
        if ((page->object_id & PAGE_UNMAPPED) != 0U) {
            node = node->next;
            continue;
        }
        /* Pages that follow each other go together, because each change may wait for all CPUs */
        const uintptr_t base = (uintptr_t)page->object_id;
        size_t length = 0U;
        list_head_t *end = node;
        while (length < UNMAP_AT_ONCE * PAGE_SIZE && end != &region->pages &&
               page_of(end)->object_id == base + length) {
            length += PAGE_SIZE;
            end = end->next;
        }
        kstatus_t status = (kstatus_t)prot_domain_unmap_region(aspace->prot_domain, base, length);
        if (status != K_OK) return status;
        for (; node != end; node = node->next) page_of(node)->object_id |= PAGE_UNMAPPED;
        done += PAGES_AT_ONCE + length / PAGE_SIZE;
        if (done >= UNMAP_AT_ONCE + PAGES_AT_ONCE) {
            sched_pause_long_work();
            done = 0U;
        }
    }
    const kstatus_t status = shared_pages_unmap(aspace, region);
    if (status != K_OK) return status;
    if (!region_flush(aspace, region)) return K_ERR_TIMEOUT;
    demand_region_free_pages(aspace, region);
    return K_OK;
}

void demand_region_split(vm_region_t *from, vm_region_t *to) {
    list_head_t *node = from->pages.next;
    while (node != &from->pages) {
        list_head_t *next = node->next;
        if (page_of(node)->object_id >= to->base) {
            list_del(node);
            list_add_tail(node, &to->pages);
        }
        node = next;
    }
}
